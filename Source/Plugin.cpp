#include <juce_audio_utils/juce_audio_utils.h>
#include <atomic>
#include <cmath>

static juce::String ru (const char* s) { return juce::String::fromUTF8 (s); }

class TimerProcessor : public juce::AudioProcessor
{
public:
    juce::AudioProcessorValueTreeState params;
    std::atomic<double> left { 300.0 };
    std::atomic<bool> running { false };
    std::atomic<bool> stopBeep { false };

    TimerProcessor()
        : AudioProcessor (BusesProperties()
              .withInput  ("In",  juce::AudioChannelSet::stereo(), true)
              .withOutput ("Out", juce::AudioChannelSet::stereo(), true)),
          params (*this, nullptr, "STATE", layout()) {}

    static juce::AudioProcessorValueTreeState::ParameterLayout layout()
    {
        using I = juce::AudioParameterInt;
        using B = juce::AudioParameterBool;
        return { std::make_unique<I> (juce::ParameterID { "h", 1 }, "Hours", 0, 23, 0),
                 std::make_unique<I> (juce::ParameterID { "m", 1 }, "Minutes", 0, 59, 5),
                 std::make_unique<I> (juce::ParameterID { "s", 1 }, "Seconds", 0, 59, 0),
                 std::make_unique<B> (juce::ParameterID { "sync", 1 }, "Sync with play", false),
                 std::make_unique<B> (juce::ParameterID { "beep", 1 }, "Beep", true) };
    }

    float value (const char* id) const { return params.getRawParameterValue (id)->load(); }
    double duration() const { return value ("h") * 3600.0 + value ("m") * 60.0 + value ("s"); }

    void reset_()
    {
        running = false;
        stopBeep = true;
        left = duration();
    }

    void toggle()
    {
        if (running) { running = false; return; }
        stopBeep = true;
        if (left <= 0.0) left = duration();
        running = left > 0.0;
    }

    void prepareToPlay (double sr, int) override { rate = sr; beepLeft = 0; }
    void releaseResources() override {}

    bool isBusesLayoutSupported (const BusesLayout& l) const override
    {
        auto out = l.getMainOutputChannelSet();
        return out == l.getMainInputChannelSet()
            && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
    }

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        if (stopBeep.exchange (false)) beepLeft = 0;

        bool playing = false;
        if (auto* head = getPlayHead())
            if (auto pos = head->getPosition())
                playing = pos->getIsPlaying();

        if (running && (value ("sync") < 0.5f || playing))
        {
            double old = left.load();
            double now = juce::jmax (0.0, old - buffer.getNumSamples() / rate);

            if (left.compare_exchange_strong (old, now) && now <= 0.0)
            {
                running = false;
                if (value ("beep") > 0.5f) { beepLeft = (int) (rate * 3.0); phase = 0.0; }
            }
        }

        // Звук добавляется поверх сигнала: три секунды коротких гудков
        for (int i = 0; i < buffer.getNumSamples() && beepLeft > 0; ++i, --beepLeft)
        {
            bool on = std::fmod (beepLeft / rate, 0.5) > 0.25;
            float v = on ? 0.25f * (float) std::sin (phase) : 0.0f;
            phase += juce::MathConstants<double>::twoPi * 880.0 / rate;

            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                buffer.addSample (ch, i, v);
        }
    }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Countdown Timer"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& data) override
    {
        if (auto xml = params.copyState().createXml())
            copyXmlToBinary (*xml, data);
    }

    void setStateInformation (const void* data, int size) override
    {
        if (auto xml = getXmlFromBinary (data, size))
        {
            params.replaceState (juce::ValueTree::fromXml (*xml));
            reset_();
        }
    }

private:
    double rate = 44100.0, phase = 0.0;
    int beepLeft = 0;
};

class TimerEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit TimerEditor (TimerProcessor& p) : AudioProcessorEditor (p), proc (p)
    {
        const char* ids[]   = { "h", "m", "s" };
        const char* names[] = { "Часы", "Минуты", "Секунды" };

        for (int i = 0; i < 3; ++i)
        {
            sliders[i].setSliderStyle (juce::Slider::IncDecButtons);
            sliders[i].setTextBoxStyle (juce::Slider::TextBoxAbove, false, 90, 28);
            addAndMakeVisible (sliders[i]);
            attach[i] = std::make_unique<SA> (p.params, ids[i], sliders[i]);
            sliders[i].onValueChange = [this] { proc.reset_(); };

            labels[i].setText (ru (names[i]), juce::dontSendNotification);
            labels[i].setJustificationType (juce::Justification::centred);
            addAndMakeVisible (labels[i]);
        }

        start.onClick = [this] { proc.toggle(); timerCallback(); };
        reset.setButtonText (ru ("Сброс"));
        reset.onClick = [this] { proc.reset_(); timerCallback(); };
        sync.setButtonText (ru ("Только при Play"));
        beep.setButtonText (ru ("Сигнал в конце"));

        for (auto* c : { (juce::Component*) &start, (juce::Component*) &reset,
                         (juce::Component*) &sync, (juce::Component*) &beep })
            addAndMakeVisible (c);

        syncAttach = std::make_unique<BA> (p.params, "sync", sync);
        beepAttach = std::make_unique<BA> (p.params, "beep", beep);

        setSize (360, 300);
        startTimerHz (20);
        timerCallback();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff1e2227));

        int t = (int) std::ceil (proc.left.load() - 0.001);
        auto text = juce::String::formatted ("%02d:%02d:%02d", t / 3600, t / 60 % 60, t % 60);

        g.setColour (t <= 10 ? juce::Colours::orangered : juce::Colours::orange);
        g.setFont (juce::Font (juce::FontOptions (64.0f, juce::Font::bold)));
        g.drawText (text, 0, 10, getWidth(), 80, juce::Justification::centred);
    }

    void resized() override
    {
        for (int i = 0; i < 3; ++i)
        {
            labels[i].setBounds (15 + i * 115, 95, 100, 20);
            sliders[i].setBounds (15 + i * 115, 118, 100, 62);
        }
        start.setBounds (20, 198, 155, 40);
        reset.setBounds (185, 198, 155, 40);
        sync.setBounds (20, 252, 160, 30);
        beep.setBounds (190, 252, 160, 30);
    }

private:
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;

    void timerCallback() override
    {
        start.setButtonText (ru (proc.running ? "Пауза" : "Старт"));
        repaint();
    }

    TimerProcessor& proc;
    juce::Slider sliders[3];
    juce::Label labels[3];
    juce::TextButton start, reset;
    juce::ToggleButton sync, beep;
    std::unique_ptr<SA> attach[3];
    std::unique_ptr<BA> syncAttach, beepAttach;
};

juce::AudioProcessorEditor* TimerProcessor::createEditor() { return new TimerEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new TimerProcessor(); }
