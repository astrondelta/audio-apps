// VST3 Host: a mono (default) or stereo input -> VST3 -> stereo output.
#include <juce_audio_utils/juce_audio_utils.h>
#include <iostream>
using namespace juce;

//==============================================================================
/** Writes a 24-bit stereo WAV on a background thread. start/stop: message thread. push: audio thread. */
class Recorder
{
public:
    Recorder() : thread ("WAV writer") {}
    ~Recorder() { stop(); thread.stopThread (5000); }

    /** Returns an error message, or an empty string if recording started. Never overwrites a file. */
    String start (const File& folder, double rate)
    {
        stop();
        if (folder.createDirectory().failed() || ! folder.hasWriteAccess())
            return "Can't save in this folder: " + folder.getFullPathName();
        file = folder.getChildFile (Time::getCurrentTime().formatted ("Recording %Y-%m-%d %H.%M.%S.wav")).getNonexistentSibling();
        auto fs = std::make_unique<FileOutputStream> (file);
        if (fs->failedToOpen()) return "Can't create " + file.getFullPathName();
        std::unique_ptr<OutputStream> os = std::move (fs);
        WavAudioFormat wav;
        auto w = wav.createWriterFor (os, AudioFormatWriterOptions{}.withSampleRate (rate).withNumChannels (2).withBitsPerSample (24));
        if (w == nullptr) { os.reset(); file.deleteFile(); return "Can't write a WAV at this sample rate."; }
        thread.startThread();
        auto tw = std::make_unique<AudioFormatWriter::ThreadedWriter> (w.release(), thread, jmax (65536, (int) rate * 4));
        tw->setFlushInterval ((int) rate * 2); // keeps the file readable if the app dies mid-take
        frames = 0; dropped = 0; interrupted = false; sampleRate = rate;
        const SpinLock::ScopedLockType sl (lock);
        writer = std::move (tw);
        return {};
    }

    /** Finishes the file and returns a warning, or an empty string if the file is complete. */
    String stop()
    {
        std::unique_ptr<AudioFormatWriter::ThreadedWriter> old;
        { const SpinLock::ScopedLockType sl (lock); std::swap (old, writer); }
        if (old == nullptr) return {};
        old.reset(); // writes out what's left and finishes the header
        WavAudioFormat wav;
        std::unique_ptr<AudioFormatReader> rd (wav.createReaderFor (new FileInputStream (file), true));
        if (rd == nullptr ? frames.load() > 0 : rd->lengthInSamples < frames.load())
            return "The file is shorter than it should be. The disk may be full.";
        if (dropped.load() > 0) return "The disk couldn't keep up, so some audio is missing from this recording.";
        return {};
    }

    void push (const float* l, const float* r, int n)
    {
        const SpinLock::ScopedTryLockType sl (lock);
        if (! sl.isLocked() || writer == nullptr || interrupted.load()) return;
        const float* ch[] = { l, r };
        if (writer->write (ch, n)) frames += n; else dropped += n;
    }
    void deviceRate (double rate) { if (isRecording() && ! exactlyEqual (rate, sampleRate)) interrupted = true; }
    void deviceStopped()          { if (isRecording()) interrupted = true; }
    bool isRecording() const   { return writer != nullptr; }
    bool wasInterrupted() const { return interrupted.load(); }
    double seconds() const     { return (double) frames.load() / sampleRate; }
    File getFile() const       { return file; }

private:
    TimeSliceThread thread;
    SpinLock lock;
    std::unique_ptr<AudioFormatWriter::ThreadedWriter> writer;
    std::atomic<int64> frames { 0 }, dropped { 0 };
    std::atomic<bool> interrupted { false };
    double sampleRate = 48000;
    File file;
};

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
            recorder.push (l, r, len); // after the plugin, before mute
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

    void audioDeviceAboutToStart (AudioIODevice* d) override { recorder.deviceRate (d->getCurrentSampleRate()); configure (d->getCurrentSampleRate(), d->getCurrentBufferSizeSamples()); }
    void audioDeviceStopped() override { recorder.deviceStopped(); }
    Recorder recorder;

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

namespace Theme
{
    const Colour bg { 0xff111418 }, card { 0xff1a1f25 }, control { 0xff272e37 }, line { 0xff323b46 },
                 text { 0xfff1f4f7 }, dim { 0xff929daa }, accent { 0xff3fa9f5 },
                 green { 0xff35c977 }, yellow { 0xfff5d042 }, red { 0xfff04b45 };
}

struct ModernLook : public LookAndFeel_V4
{
    ModernLook() : LookAndFeel_V4 ({ Theme::bg, Theme::control, Theme::card, Theme::line, Theme::text,
                                     Theme::control, Colours::white, Theme::accent, Theme::text })
    {
        setColour (TextButton::buttonColourId, Theme::control);
        setColour (ComboBox::backgroundColourId, Theme::control);
        setColour (PopupMenu::highlightedBackgroundColourId, Theme::accent);
        setColour (ToggleButton::tickColourId, Theme::accent); // the default is white, which hides the knob
        setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
        setColour (Slider::textBoxTextColourId, Theme::text);
    }
    Font getTextButtonFont (TextButton&, int) override { return FontOptions (14.0f, Font::bold); }
    Font getComboBoxFont (ComboBox&) override { return FontOptions (14.0f); }
    void drawButtonBackground (Graphics& g, Button& b, const Colour& c, bool over, bool down) override
    {
        auto col = down ? c.darker (0.2f) : over ? c.brighter (0.12f) : c;
        g.setColour (col.withMultipliedAlpha (b.isEnabled() ? 1.0f : 0.45f));
        g.fillRoundedRectangle (b.getLocalBounds().toFloat(), 8.0f);
    }
    void drawComboBox (Graphics& g, int w, int h, bool, int, int, int, int, ComboBox& b) override
    {
        g.setColour (b.isMouseOver (true) ? Theme::control.brighter (0.1f) : Theme::control);
        g.fillRoundedRectangle (0, 0, (float) w, (float) h, 8.0f);
        Path p; const float x = (float) w - 18, y = (float) h * 0.5f;
        p.startNewSubPath (x - 4, y - 2); p.lineTo (x, y + 2.5f); p.lineTo (x + 4, y - 2);
        g.setColour (Theme::dim); g.strokePath (p, PathStrokeType (1.8f, PathStrokeType::curved, PathStrokeType::rounded));
    }
    void drawLinearSlider (Graphics& g, int x, int y, int w, int h, float pos, float, float, Slider::SliderStyle, Slider&) override
    {
        const float cy = (float) y + (float) h * 0.5f, fx = (float) x;
        g.setColour (Theme::control); g.fillRoundedRectangle (fx, cy - 2.5f, (float) w, 5, 2.5f);
        g.setColour (Theme::accent);  g.fillRoundedRectangle (fx, cy - 2.5f, jmax (0.0f, pos - fx), 5, 2.5f);
        g.setColour (Colours::white); g.fillEllipse (pos - 8, cy - 8, 16, 16);
    }
    void drawToggleButton (Graphics& g, ToggleButton& b, bool, bool) override // a switch
    {
        const bool on = b.getToggleState(); const float a = b.isEnabled() ? 1.0f : 0.45f, y = ((float) b.getHeight() - 22) * 0.5f;
        const auto onCol = b.findColour (ToggleButton::tickColourId);
        g.setColour ((on ? onCol : Theme::line).withMultipliedAlpha (a)); g.fillRoundedRectangle (0, y, 40, 22, 11);
        g.setColour ((on ? Colours::white : Theme::dim).withAlpha (a)); g.fillEllipse (on ? 21.0f : 3.0f, y + 3, 16, 16);
        g.setColour ((on ? Theme::text : Theme::dim).withAlpha (a)); g.setFont (FontOptions (14.0f, on ? Font::bold : Font::plain));
        g.drawText (b.getButtonText(), b.getLocalBounds().withTrimmedLeft (50), Justification::centredLeft);
    }
};

/** Horizontal level bar, -60 to 0 dB. The colour belongs to the position: green, then yellow, then red. */
struct Meter : public Component
{
    static constexpr int textWidth = 56;
    static float position (float db) { return jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f); }

    void set (std::atomic<float>& a)
    {
        const float v = a.exchange (0.0f);
        level = jmax (v, level * 0.85f);
        if (v >= hold) { hold = v; holdFrames = 45; }          // hold the peak for 1.5 s, then let it fall
        else if (--holdFrames < 0) hold = jmax (v, hold * 0.9f);
        repaint();
    }
    void paint (Graphics& g) override
    {
        auto all = getLocalBounds().toFloat();
        auto txt = all.removeFromRight ((float) textWidth);
        const auto bar = all;
        ColourGradient grad (Theme::green, bar.getX(), 0, Theme::red, bar.getRight(), 0, false);
        grad.addColour (position (-24), Theme::green);
        grad.addColour (position (-10), Theme::yellow);
        grad.addColour (position (-2),  Theme::red);

        Path shape; shape.addRoundedRectangle (bar, bar.getHeight() * 0.5f);
        {
            Graphics::ScopedSaveState save (g);
            g.reduceClipRegion (shape);
            g.fillAll (Theme::control);
            g.setGradientFill (grad); g.setOpacity (0.13f); g.fillRect (bar);
            const auto db = Decibels::gainToDecibels (level, -100.0f), hdb = Decibels::gainToDecibels (hold, -100.0f);
            g.setGradientFill (grad); g.fillRect (bar.withWidth (bar.getWidth() * position (db)));
            if (hdb > -60)
            {
                const float x = bar.getX() + bar.getWidth() * position (hdb);
                g.setColour (grad.getColourAtPosition (position (hdb)).brighter (0.3f));
                g.fillRect (jmin (x, bar.getRight() - 6) - 1.5f, bar.getY(), 3.0f, bar.getHeight());
            }
        }
        const auto hdb = Decibels::gainToDecibels (hold, -100.0f);
        g.setColour (hdb >= 0 ? Theme::red : Theme::dim);
        g.setFont (FontOptions (13.0f));
        g.drawText (hdb <= -60 ? String ("-inf") : String (hdb, 1), txt, Justification::centredRight);
    }
    float level = 0, hold = 0; int holdFrames = 0;
};

//==============================================================================
class MainView : public Component, private Timer, private ChangeListener
{
public:
    explicit MainView (bool preview = false)
    {
        PropertiesFile::Options o;
        o.applicationName = "VST3 Host"; o.filenameSuffix = "settings";
        o.folderName = "VST3 Host"; o.osxLibrarySubFolder = "Application Support";
        props.setStorageParameters (o);
        formats.addFormat (std::make_unique<VST3PluginFormat>());

        for (auto* c : std::initializer_list<Component*> { &load, &edit, &unload, &audio, &name, &status, &device, &modeL, &modeBox, &input, &inputR, &gain,
                                                           &mute, &bypass, &rec, &folder, &reveal, &recTime, &recInfo, &inL, &gainL, &mi, &ml, &mr, &lIn, &lL, &lR })
            addAndMakeVisible (c);
        name.setFont (FontOptions (26.0f, Font::bold));
        status.setFont (FontOptions (14.0f));
        device.setFont (FontOptions (13.0f)); device.setColour (Label::textColourId, Theme::dim);
        for (auto* l : { &modeL, &inL, &gainL, &lIn, &lL, &lR }) { l->setColour (Label::textColourId, Theme::dim); l->setFont (FontOptions (14.0f)); }
        for (auto* l : { &name, &status, &device, &modeL, &inL, &gainL, &lIn, &lL, &lR }) l->setBorderSize ({});
        load.setColour (TextButton::buttonColourId, Theme::accent);
        mute.setColour (ToggleButton::tickColourId, Theme::red);
        bypass.setColour (ToggleButton::tickColourId, Theme::yellow);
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

        rec.setColour (TextButton::buttonColourId, Theme::red);
        recTime.setFont (FontOptions (20.0f, Font::bold)); recInfo.setFont (FontOptions (13.0f));
        recInfo.setColour (Label::textColourId, Theme::dim);
        rec.onClick    = [this] { if (engine.recorder.isRecording()) stopRecording(); else startRecording(); };
        reveal.onClick = [this] { auto f = engine.recorder.getFile(); if (f.existsAsFile()) f.revealToUser(); else { saveFolder().createDirectory(); saveFolder().revealToUser(); } };
        folder.onClick = [this]
        {
            chooser = std::make_unique<FileChooser> ("Choose where to save recordings", saveFolder());
            chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories, [this] (const FileChooser& fc)
            {
                if (! fc.getResult().isDirectory()) return;
                props.getUserSettings()->setValue ("recordFolder", fc.getResult().getFullPathName());
                showFolder();
            });
        };
        showFolder();

        setSize (640, 632);
        setPlugin (nullptr);
        if (preview) // sample levels, no audio device: used by --snapshot
        {
            input.addItem ("1: Input 1", 1); input.setSelectedId (1, dontSendNotification);
            device.setText ("Preview", dontSendNotification);
            engine.inPeak = 0.1f; engine.lPeak = 0.45f; engine.rPeak = 0.97f;
            timerCallback();
            return;
        }
        devices.addChangeListener (this);
        auto start = [safe = SafePointer<MainView> (this)] (bool granted) { if (safe) safe->startAudio (granted); };
        RuntimePermissions::request (RuntimePermissions::recordAudio, start);
        startTimerHz (30);
    }

    ~MainView() override
    {
        stopTimer();
        devices.removeChangeListener (this);
        engine.recorder.stop(); // finish the file before anything else
        devices.removeAudioCallback (&engine);
        editor.reset();
        engine.setPlugin (nullptr);
        devices.closeAudioDevice();
    }

    void paint (Graphics& g) override
    {
        g.fillAll (Theme::bg);
        g.setColour (Theme::card);
        for (auto& c : { inputCard, levelCard, recCard }) g.fillRoundedRectangle (c.toFloat(), 14.0f);
        g.setColour (Theme::dim); g.setFont (FontOptions (12.0f));
        for (int db : { -48, -36, -24, -12, -6, 0 }) // meter scale
        {
            const int x = mi.getX() + roundToInt ((float) (mi.getWidth() - Meter::textWidth) * Meter::position ((float) db));
            g.drawText (String (db), x - 18, mr.getBottom() + 6, 36, 14, Justification::centred);
        }
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (24);
        auto head = r.removeFromTop (58);
        audio.setBounds (head.removeFromRight (140).withHeight (36)); head.removeFromRight (12);
        name.setBounds (head.removeFromTop (34)); status.setBounds (head);
        r.removeFromTop (14);
        auto b = r.removeFromTop (40); const int bw = (b.getWidth() - 20) / 3;
        for (auto* x : { &load, &edit, &unload }) { x->setBounds (b.removeFromLeft (bw)); b.removeFromLeft (10); }
        r.removeFromTop (16);

        inputCard = r.removeFromTop (162);
        auto c = inputCard.reduced (18, 17);
        auto row = [&c] (Label& l) { auto x = c.removeFromTop (36); c.removeFromTop (10); l.setBounds (x.removeFromLeft (100)); return x; };
        modeBox.setBounds (row (modeL).removeFromLeft (150));
        auto a = row (inL);
        if (inputR.isVisible()) { input.setBounds (a.removeFromLeft (a.getWidth() / 2 - 4)); a.removeFromLeft (8); inputR.setBounds (a); }
        else input.setBounds (a);
        gain.setBounds (row (gainL));
        r.removeFromTop (14);

        levelCard = r.removeFromTop (136);
        c = levelCard.reduced (18, 18);
        for (auto p : { std::make_pair (&lIn, &mi), std::make_pair (&lL, &ml), std::make_pair (&lR, &mr) })
        { auto m = c.removeFromTop (18); c.removeFromTop (12); p.first->setBounds (m.removeFromLeft (100)); p.second->setBounds (m); }
        r.removeFromTop (14);
        recCard = r.removeFromTop (90);
        c = recCard.reduced (18, 12);
        auto top = c.removeFromTop (36); c.removeFromTop (8);
        rec.setBounds (top.removeFromLeft (110)); top.removeFromLeft (16);
        reveal.setBounds (top.removeFromRight (100)); top.removeFromRight (8);
        folder.setBounds (top.removeFromRight (100)); recTime.setBounds (top); recInfo.setBounds (c);
        r.removeFromTop (14);
        auto t = r.removeFromTop (30); mute.setBounds (t.removeFromLeft (150)); bypass.setBounds (t.removeFromLeft (170));
        device.setBounds (t); device.setJustificationType (Justification::centredRight);
    }

    void previewStereo() { input.addItem ("2: Input 2", 2); inputR.addItem ("2: Input 2", 2); inputR.setSelectedId (2, dontSendNotification); modeBox.setSelectedId (2, sendNotificationSync); }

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
    File saveFolder()
    {
        const auto p = props.getUserSettings()->getValue ("recordFolder");
        return p.isNotEmpty() ? File (p) : File::getSpecialLocation (File::userMusicDirectory).getChildFile ("VST3 Host");
    }
    void showFolder()
    {
        auto p = saveFolder().getFullPathName(); const auto home = File::getSpecialLocation (File::userHomeDirectory).getFullPathName();
        if (p.startsWith (home)) p = "~" + p.substring (home.length());
        recInfo.setText ("Saves to " + p, dontSendNotification);
        recInfo.setTooltip (saveFolder().getFullPathName());
    }
    void startRecording()
    {
        auto* d = devices.getCurrentAudioDevice();
        if (d == nullptr || ! d->isPlaying()) { error ("No audio device is running. Pick one in Audio settings."); return; }
        const auto err = engine.recorder.start (saveFolder(), d->getCurrentSampleRate());
        if (err.isNotEmpty()) { error (err); return; }
        rec.setButtonText ("Stop"); folder.setEnabled (false);
        recInfo.setText (engine.recorder.getFile().getFileName(), dontSendNotification);
    }
    void stopRecording()
    {
        const bool cut = engine.recorder.wasInterrupted();
        const auto warning = engine.recorder.stop();
        rec.setButtonText ("Record"); folder.setEnabled (true);
        recInfo.setText ("Saved " + engine.recorder.getFile().getFileName(), dontSendNotification);
        if (warning.isNotEmpty()) error (warning);
        else if (cut) error ("Recording stopped because the audio device changed. The part before that is saved.");
    }
    void updateRecording()
    {
        if (engine.recorder.isRecording() && engine.recorder.wasInterrupted()) stopRecording();
        const int t = (int) engine.recorder.seconds();
        recTime.setText (String (t / 60).paddedLeft ('0', 2) + ":" + String (t % 60).paddedLeft ('0', 2), dontSendNotification);
        recTime.setColour (Label::textColourId, engine.recorder.isRecording() ? Theme::red : Theme::text);
    }
    void showAudioSettings()
    {
        auto c = std::make_unique<AudioDeviceSelectorComponent> (devices, 1, 256, 2, 2, false, false, false, false);
        c->setSize (520, 460);
        DialogWindow::LaunchOptions o;
        o.content.setOwned (c.release()); o.dialogTitle = "Audio settings"; o.useNativeTitleBar = true; o.resizable = false;
        o.dialogBackgroundColour = Theme::bg;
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
        status.setColour (Label::textColourId, engine.matchesInput() ? Theme::green : Theme::dim);
        edit.setEnabled (p != nullptr); unload.setEnabled (p != nullptr); bypass.setEnabled (p != nullptr);
    }
    void openEditor()
    {
        if (editor) { editor->toFront (true); return; }
        if (auto* p = engine.getPlugin())
            editor = std::make_unique<EditorWindow> (*p, [safe = SafePointer<MainView> (this)] { if (safe) safe->editor.reset(); });
    }
    void error (const String& s) { AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "VST3 Host", s); }
    void timerCallback() override { mi.set (engine.inPeak); ml.set (engine.lPeak); mr.set (engine.rPeak); updateRecording(); }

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
    Rectangle<int> inputCard, levelCard, recCard;
    TextButton rec { "Record" }, folder { "Folder..." }, reveal { "Show file" };
    Label recTime { {}, "00:00" }, recInfo;
    TooltipWindow tips { this };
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

/** --test-record folder: records through the device callback (muted) and checks the file sample by sample. */
static int runRecordTest (const File& dir)
{
    auto one = [&] (double rate, int block, int blocks)
    {
        Engine e; e.configure (rate, block); e.setPlugin (nullptr); e.setStereoInput (true);
        if (auto err = e.recorder.start (dir, rate); err.isNotEmpty()) { std::cout << "FAIL " << err << std::endl; return false; }
        std::vector<float> a ((size_t) block), b ((size_t) block), o1 ((size_t) block), o2 ((size_t) block), refA, refB; Random rnd (7);
        for (int i = 0; i < blocks; ++i)
        {
            for (auto& x : a) x = rnd.nextFloat() - 0.5f;
            for (auto& x : b) x = rnd.nextFloat() - 0.5f;
            refA.insert (refA.end(), a.begin(), a.end()); refB.insert (refB.end(), b.begin(), b.end());
            const float* in[] = { a.data(), b.data() }; float* out[] = { o1.data(), o2.data() };
            e.audioDeviceIOCallbackWithContext (in, 2, out, 2, block, {});
            if (i % 50 == 0) Thread::sleep (5);
        }
        const auto warn = e.recorder.stop(); const auto f = e.recorder.getFile();
        WavAudioFormat wav; std::unique_ptr<AudioFormatReader> rd (wav.createReaderFor (new FileInputStream (f), true));
        if (rd == nullptr) { std::cout << "FAIL unreadable" << std::endl; return false; }
        AudioBuffer<float> got (2, (int) rd->lengthInSamples); rd->read (&got, 0, got.getNumSamples(), 0, true, true);
        float worst = 0; const bool len = got.getNumSamples() == (int) refA.size();
        for (int i = 0; len && i < got.getNumSamples(); ++i)
            worst = jmax (worst, std::abs (got.getSample (0, i) - refA[(size_t) i]), std::abs (got.getSample (1, i) - refB[(size_t) i]));
        const bool ok = warn.isEmpty() && len && worst < 1.0e-6f && (int) rd->bitsPerSample == 24 && rd->numChannels == 2 && exactlyEqual (rd->sampleRate, rate) && exactlyEqual (o1[0], 0.0f);
        std::cout << (ok ? "PASS " : "FAIL ") << f.getFileName() << " | " << rd->sampleRate << " Hz, " << (int) rd->bitsPerSample << "-bit, " << (int) rd->numChannels
                  << " ch, " << got.getNumSamples() << "/" << refA.size() << " samples, worst error " << worst << " " << warn << std::endl;
        return ok;
    };
    bool ok = one (44100, 512, 900);
    ok = one (48000, 64, 5000) && ok;
    ok = one (96000, 1024, 900) && ok; // also covers two takes in the same second

    Engine e; e.configure (48000, 512); e.recorder.start (dir, 48000);
    e.recorder.deviceRate (96000);
    const bool cut = e.recorder.wasInterrupted(); e.recorder.stop();
    std::cout << (cut ? "PASS" : "FAIL") << " rate change stops recording" << std::endl;
    Recorder bad; const bool refused = bad.start (File ("/System/nope"), 48000).isNotEmpty() && ! bad.isRecording();
    std::cout << (refused ? "PASS" : "FAIL") << " unwritable folder refused" << std::endl;
    return ok && cut && refused ? 0 : 1;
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
        if (args.size() >= 2 && args[0] == "--test-record")
        {
            MessageManager::callAsync ([path = args[1]] { setRet (runRecordTest (File (path))); getInstance()->quit(); });
            return;
        }
        LookAndFeel::setDefaultLookAndFeel (&look);
        if (args.size() >= 2 && args[0] == "--snapshot") // draws the window to a PNG, with sample meter levels
        {
            MainView v (true);
            if (args.contains ("--stereo")) v.previewStereo();
            auto img = v.createComponentSnapshot (v.getLocalBounds(), true, 2.0f);
            FileOutputStream f { File (args[1]) }; f.setPosition (0); f.truncate();
            PNGImageFormat().writeImageToStream (img, f);
            MessageManager::callAsync ([] { getInstance()->quit(); });
            return;
        }
        window = std::make_unique<Window>();
    }
    void shutdown() override { window.reset(); LookAndFeel::setDefaultLookAndFeel (nullptr); }
    void systemRequestedQuit() override { quit(); }
private:
    static void setRet (int r) { getInstance()->setApplicationReturnValue (r); }
    struct Window : public DocumentWindow
    {
        Window() : DocumentWindow ("VST3 Host", Theme::bg, closeButton | minimiseButton)
        {
            setUsingNativeTitleBar (true);
            setContentOwned (new MainView(), true);
            centreWithSize (getWidth(), getHeight());
            setVisible (true);
        }
        void closeButtonPressed() override { JUCEApplication::getInstance()->systemRequestedQuit(); }
    };
    ModernLook look;
    std::unique_ptr<Window> window;
};
START_JUCE_APPLICATION (App)
