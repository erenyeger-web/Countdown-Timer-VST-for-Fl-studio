#include <juce_audio_utils/juce_audio_utils.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

static juce::String ru (const char* s) { return juce::String::fromUTF8 (s); }

class TimerProcessor : public juce::AudioProcessor
{
public:
    juce::AudioProcessorValueTreeState params;
    std::atomic<double> left { 300.0 };
    std::atomic<bool> running { false };
    std::atomic<bool> stopBeep { false };
    std::atomic<bool> previewBeep { false };
    std::atomic<bool> resetFlag { false };

    TimerProcessor()
        : AudioProcessor (BusesProperties()
              .withInput  ("In",  juce::AudioChannelSet::stereo(), true)
              .withOutput ("Out", juce::AudioChannelSet::stereo(), true)),
          params (*this, nullptr, "STATE", layout()) {}

    static juce::AudioProcessorValueTreeState::ParameterLayout layout()
    {
        using I = juce::AudioParameterInt;
        using B = juce::AudioParameterBool;
        using C = juce::AudioParameterChoice;

        juce::StringArray soundNames;
        soundNames.add (ru ("Поющая чаша"));
        soundNames.add (ru ("Хрустальный звон"));
        soundNames.add (ru ("Дзен-колокол"));
        soundNames.add (ru ("Глубокий гонг"));
        soundNames.add (ru ("Классический писк"));

        return { std::make_unique<I> (juce::ParameterID { "h", 1 }, "Hours", 0, 23, 0),
                 std::make_unique<I> (juce::ParameterID { "m", 1 }, "Minutes", 0, 59, 5),
                 std::make_unique<I> (juce::ParameterID { "s", 1 }, "Seconds", 0, 59, 0),
                 std::make_unique<B> (juce::ParameterID { "sync", 1 }, "Sync with play", false),
                 std::make_unique<B> (juce::ParameterID { "beep", 1 }, "Beep", true),
                 std::make_unique<C> (juce::ParameterID { "sound", 1 }, "Sound", soundNames, 0) };
    }

    float value (const char* id) const { return params.getRawParameterValue (id)->load(); }
    double duration() const { return value ("h") * 3600.0 + value ("m") * 60.0 + value ("s"); }

    void reset_()
    {
        running.store (false);
        stopBeep.store (true);
        resetFlag.store (true);
        left.store (duration());
    }

    void toggle()
    {
        if (running.load())
        {
            running.store (false);
            return;
        }
        stopBeep.store (true);
        if (left.load() <= 0.001)
            left.store (duration());
        running.store (left.load() > 0.0);
    }

    void triggerPreview()
    {
        previewBeep.store (true);
    }

    void prepareToPlay (double sr, int) override
    {
        rate = (sr > 0.0) ? sr : 44100.0;
        soundActive = false;
        soundTime = 0.0;
    }

    void releaseResources() override {}

    bool isBusesLayoutSupported (const BusesLayout& l) const override
    {
        auto out = l.getMainOutputChannelSet();
        return out == l.getMainInputChannelSet()
            && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
    }

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        if (resetFlag.exchange (false))
        {
            running.store (false);
            left.store (duration());
            soundActive = false;
        }

        if (stopBeep.exchange (false))
            soundActive = false;

        if (previewBeep.exchange (false))
            startAlarmSound();

        bool playing = false;
        if (auto* head = getPlayHead())
            if (auto pos = head->getPosition())
                playing = pos->getIsPlaying();

        if (running.load() && (value ("sync") < 0.5f || playing))
        {
            double old = left.load();
            double now = juce::jmax (0.0, old - buffer.getNumSamples() / rate);

            if (left.compare_exchange_strong (old, now) && now <= 0.0)
            {
                running.store (false);
                if (value ("beep") > 0.5f)
                    startAlarmSound();
            }
        }

        if (soundActive)
        {
            const double twoPi = juce::MathConstants<double>::twoPi;
            const int numSamples = buffer.getNumSamples();
            const int numChannels = buffer.getNumChannels();

            for (int i = 0; i < numSamples && soundActive; ++i)
            {
                double t = soundTime;
                float sample = 0.0f;

                switch (activeSoundType)
                {
                    case 0: // Поющая чаша
                    {
                        double env = std::min (1.0, t / 0.045) * std::exp (-t * 0.95);
                        double s = 0.55 * std::sin (twoPi * 220.0 * t)
                                 + 0.35 * std::sin (twoPi * 221.6 * t)
                                 + 0.22 * std::sin (twoPi * 608.0 * t) * std::exp (-t * 0.6)
                                 + 0.10 * std::sin (twoPi * 1165.0 * t) * std::exp (-t * 1.4);
                        sample = (float) (0.28 * env * s);
                        break;
                    }
                    case 1: // Хрустальный звон
                    {
                        auto note = [&] (double start, double freq) -> double
                        {
                            if (t < start) return 0.0;
                            double dt = t - start;
                            double env = std::min (1.0, dt / 0.012) * std::exp (-dt * 1.35);
                            return env * (0.75 * std::sin (twoPi * freq * dt)
                                        + 0.25 * std::sin (twoPi * freq * 2.0 * dt) * std::exp (-dt * 1.5));
                        };
                        double s = note (0.0, 528.0) + note (0.42, 660.0) + note (0.84, 792.0);
                        sample = (float) (0.22 * s);
                        break;
                    }
                    case 2: // Дзен-колокол
                    {
                        double env = std::min (1.0, t / 0.015) * std::exp (-t * 1.05);
                        double s = 0.60 * std::sin (twoPi * 330.0 * t)
                                 + 0.28 * std::sin (twoPi * 660.0 * t) * std::exp (-t * 0.5)
                                 + 0.16 * std::sin (twoPi * 993.0 * t) * std::exp (-t * 1.1)
                                 + 0.08 * std::sin (twoPi * 1324.0 * t) * std::exp (-t * 1.8);
                        sample = (float) (0.27 * env * s);
                        break;
                    }
                    case 3: // Глубокий гонг
                    {
                        double env = std::min (1.0, t / 0.16) * std::exp (-t * 0.72);
                        double s = 0.55 * std::sin (twoPi * 110.0 * t)
                                 + 0.35 * std::sin (twoPi * 165.0 * t)
                                 + 0.25 * std::sin (twoPi * 220.9 * t)
                                 + 0.14 * std::sin (twoPi * 331.5 * t) * std::exp (-t * 0.5);
                        sample = (float) (0.30 * env * s);
                        break;
                    }
                    default: // Классический писк
                    {
                        double cyc = std::fmod (t, 0.5);
                        double gate = 0.0;
                        if (cyc < 0.25)
                        {
                            double fadeIn  = std::min (1.0, cyc / 0.008);
                            double fadeOut = std::min (1.0, (0.25 - cyc) / 0.008);
                            gate = fadeIn * fadeOut;
                        }
                        sample = (float) (0.22 * gate * std::sin (twoPi * 880.0 * t));
                        break;
                    }
                }

                sample = std::clamp (sample, -0.45f, 0.45f);
                for (int ch = 0; ch < numChannels; ++ch)
                    buffer.addSample (ch, i, sample);

                soundTime += 1.0 / rate;
                if (soundTime >= soundDuration)
                    soundActive = false;
            }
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
    void startAlarmSound()
    {
        activeSoundType = (int) std::round (value ("sound"));
        soundTime = 0.0;
        soundDuration = (activeSoundType == 4) ? 3.0 : (activeSoundType == 3 ? 4.8 : 4.2);
        soundActive = true;
    }

    double rate = 44100.0;
    bool soundActive = false;
    double soundTime = 0.0;
    double soundDuration = 4.2;
    int activeSoundType = 0;
};

// Минималистичный тёмный стеклянный стиль UI
class AyawaLookAndFeel : public juce::LookAndFeel_V4
{
public:
    juce::Colour accent { 0xffe6d28a };

    void drawButtonBackground (juce::Graphics& g, juce::Button& button,
                               const juce::Colour&, bool isHighlighted, bool isDown) override
    {
        auto b = button.getLocalBounds().toFloat().reduced (1.0f);
        float radius = b.getHeight() * 0.5f;

        float bgAlpha = isDown ? 0.26f : (isHighlighted ? 0.16f : 0.08f);
        g.setColour (juce::Colours::white.withAlpha (bgAlpha));
        g.fillRoundedRectangle (b, radius);

        g.setColour (juce::Colours::white.withAlpha (isHighlighted ? 0.45f : 0.22f));
        g.drawRoundedRectangle (b, radius, 1.0f);
    }

    void drawButtonText (juce::Graphics& g, juce::TextButton& button, bool, bool) override
    {
        g.setFont (juce::Font (juce::FontOptions (13.0f, juce::Font::plain)));
        g.setColour (juce::Colours::white.withAlpha (0.92f));
        g.drawFittedText (button.getButtonText(), button.getLocalBounds().reduced (6, 2),
                          juce::Justification::centred, 1);
    }

    void drawToggleButton (juce::Graphics& g, juce::ToggleButton& button,
                           bool isHighlighted, bool) override
    {
        auto b = button.getLocalBounds().toFloat();
        float boxSize = 14.0f;
        juce::Rectangle<float> box (b.getX() + 2.0f, b.getCentreY() - boxSize * 0.5f, boxSize, boxSize);

        g.setColour (juce::Colours::white.withAlpha (isHighlighted ? 0.48f : 0.25f));
        g.drawRoundedRectangle (box, 4.0f, 1.2f);

        if (button.getToggleState())
        {
            g.setColour (accent.withAlpha (0.88f));
            g.fillRoundedRectangle (box.reduced (3.0f), 2.5f);
        }

        g.setColour (juce::Colours::white.withAlpha (0.76f));
        g.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::plain)));
        g.drawText (button.getButtonText(),
                    (int) (box.getRight() + 8.0f), 0,
                    (int) (b.getWidth() - box.getRight() - 8.0f), (int) b.getHeight(),
                    juce::Justification::centredLeft, true);
    }

    void drawComboBox (juce::Graphics& g, int width, int height, bool,
                       int, int, int, int, juce::ComboBox& box) override
    {
        auto b = juce::Rectangle<float> (0.0f, 0.0f, (float) width, (float) height).reduced (1.0f);
        float r = b.getHeight() * 0.5f;

        g.setColour (juce::Colours::white.withAlpha (box.isMouseOver() ? 0.14f : 0.07f));
        g.fillRoundedRectangle (b, r);
        g.setColour (juce::Colours::white.withAlpha (box.isMouseOver() ? 0.42f : 0.20f));
        g.drawRoundedRectangle (b, r, 1.0f);

        juce::Path arrow;
        float ax = width - 16.0f;
        float ay = height * 0.5f - 2.0f;
        arrow.startNewSubPath (ax - 4.0f, ay);
        arrow.lineTo (ax, ay + 4.5f);
        arrow.lineTo (ax + 4.0f, ay);
        g.setColour (juce::Colours::white.withAlpha (0.7f));
        g.strokePath (arrow, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    juce::Font getComboBoxFont (juce::ComboBox&) override
    {
        return juce::Font (juce::FontOptions (12.5f, juce::Font::plain));
    }

    void drawPopupMenuBackground (juce::Graphics& g, int width, int height) override
    {
        g.fillAll (juce::Colour (0xff14161c));
        g.setColour (juce::Colours::white.withAlpha (0.18f));
        g.drawRect (0, 0, width, height, 1);
    }

    void drawPopupMenuItem (juce::Graphics& g, const juce::Rectangle<int>& area,
                            bool isSeparator, bool, bool isHighlighted, bool isTicked,
                            bool, const juce::String& text, const juce::String&,
                            const juce::Drawable*, const juce::Colour*) override
    {
        if (isSeparator) return;

        if (isHighlighted)
        {
            g.setColour (accent.withAlpha (0.22f));
            g.fillRect (area.reduced (2, 1));
        }

        g.setColour (isTicked ? accent : juce::Colours::white.withAlpha (0.88f));
        g.setFont (juce::Font (juce::FontOptions (12.5f, juce::Font::plain)));
        g.drawText (text, area.reduced (12, 0), juce::Justification::centredLeft, true);
    }
};

class TimerEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit TimerEditor (TimerProcessor& p) : AudioProcessorEditor (p), proc (p)
    {
        setLookAndFeel (&lnf);

        auto& rng = juce::Random::getSystemRandom();

        for (int i = 0; i < 6; ++i)
        {
            OrbBlob b;
            b.theta      = rng.nextFloat() * juce::MathConstants<float>::twoPi;
            b.phi        = (rng.nextFloat() - 0.5f) * 1.4f;
            b.speedTheta = (rng.nextFloat() * 0.008f + 0.003f) * (i % 2 == 0 ? 1.0f : -1.0f);
            b.speedPhi   = (rng.nextFloat() * 0.005f + 0.002f) * (rng.nextBool() ? 1.0f : -1.0f);
            b.distFactor = rng.nextFloat() * 0.34f + 0.14f;
            b.sizeFactor = rng.nextFloat() * 0.30f + 0.36f;
            b.hueOffset  = i * 0.055f;
            blobs.push_back (b);
        }

        particles.reserve (140);
        for (int i = 0; i < 140; ++i)
        {
            Particle3D pt;
            pt.theta      = rng.nextFloat() * juce::MathConstants<float>::twoPi;
            pt.phi        = std::acos (2.0f * rng.nextFloat() - 1.0f) - juce::MathConstants<float>::halfPi;
            pt.orbitTiltX = (rng.nextFloat() - 0.5f) * 1.2f;
            pt.orbitTiltZ = (rng.nextFloat() - 0.5f) * 1.2f;
            pt.radiusMult = 1.08f + std::pow (rng.nextFloat(), 1.3f) * 0.95f;
            pt.speed      = (rng.nextFloat() * 0.0045f + 0.0010f) * (rng.nextBool() ? 1.0f : -1.0f);
            pt.twinklePh  = rng.nextFloat() * juce::MathConstants<float>::twoPi;
            pt.twinkleSpd = rng.nextFloat() * 0.028f + 0.008f;
            pt.size       = rng.nextFloat() * 2.1f + 0.7f;
            pt.hueOffset  = (rng.nextFloat() - 0.5f) * 0.18f;
            particles.push_back (pt);
        }

        const char* ids[]   = { "h", "m", "s" };
        const char* names[] = { "ЧАСЫ", "МИН", "СЕК" };

        for (int i = 0; i < 3; ++i)
        {
            sliders[i].setSliderStyle (juce::Slider::IncDecButtons);
            sliders[i].setTextBoxStyle (juce::Slider::TextBoxAbove, false, 78, 24);
            sliders[i].setColour (juce::Slider::textBoxTextColourId, juce::Colours::white.withAlpha (0.92f));
            sliders[i].setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::white.withAlpha (0.14f));
            sliders[i].setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::white.withAlpha (0.05f));
            addAndMakeVisible (sliders[i]);
            attach[i] = std::make_unique<SA> (p.params, ids[i], sliders[i]);
            sliders[i].onValueChange = [this] { proc.reset_(); };

            labels[i].setText (ru (names[i]), juce::dontSendNotification);
            labels[i].setJustificationType (juce::Justification::centred);
            labels[i].setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.48f));
            labels[i].setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::plain)));
            addAndMakeVisible (labels[i]);
        }

        start.onClick = [this] { triggerOrbToggle(); };

        reset.setButtonText (ru ("Сброс"));
        reset.onClick = [this]
        {
            proc.reset_();
            resetFlash = 1.0f;
            updateButtonText();
            repaint();
        };

        soundBox.addItem (ru ("Поющая чаша"), 1);
        soundBox.addItem (ru ("Хрустальный звон"), 2);
        soundBox.addItem (ru ("Дзен-колокол"), 3);
        soundBox.addItem (ru ("Глубокий гонг"), 4);
        soundBox.addItem (ru ("Классический писк"), 5);
        soundBox.setColour (juce::ComboBox::textColourId, juce::Colours::white.withAlpha (0.9f));
        soundBox.setJustificationType (juce::Justification::centredLeft);
        addAndMakeVisible (soundBox);
        soundAttach = std::make_unique<CA> (p.params, "sound", soundBox);

        testSound.setButtonText (ru ("Тест"));
        testSound.onClick = [this] { proc.triggerPreview(); };

        sync.setButtonText (ru ("Только при Play"));
        beep.setButtonText (ru ("Сигнал в конце"));

        for (auto* c : { (juce::Component*) &start, (juce::Component*) &reset,
                         (juce::Component*) &testSound, (juce::Component*) &sync,
                         (juce::Component*) &beep })
            addAndMakeVisible (c);

        syncAttach = std::make_unique<BA> (p.params, "sync", sync);
        beepAttach = std::make_unique<BA> (p.params, "beep", beep);

        setResizable (true, true);
        setResizeLimits (340, 490, 960, 1100);
        setSize (400, 580);

        updateButtonText();
        startTimerHz (60);
    }

    ~TimerEditor() override
    {
        setLookAndFeel (nullptr);
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        auto b = getLocalBounds().toFloat();
        if (b.getWidth() > 1.0f && b.getHeight() > 1.0f)
        {
            targetMouseX = std::clamp ((e.position.x / b.getWidth()) * 2.0f - 1.0f, -1.0f, 1.0f);
            targetMouseY = std::clamp ((e.position.y / b.getHeight()) * 2.0f - 1.0f, -1.0f, 1.0f);
        }

        juce::Point<float> orbCenter;
        float orbRadius = 0.0f;
        getOrbGeometry (orbCenter, orbRadius);

        bool over = e.position.getDistanceFrom (orbCenter) <= orbRadius * 1.06f;
        if (over != isHoveringOrb)
        {
            isHoveringOrb = over;
            setMouseCursor (over ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        juce::Point<float> orbCenter;
        float orbRadius = 0.0f;
        getOrbGeometry (orbCenter, orbRadius);

        if (e.position.getDistanceFrom (orbCenter) <= orbRadius * 1.0
