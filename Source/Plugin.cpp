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
                    case 0:
                    {
                        double env = std::min (1.0, t / 0.045) * std::exp (-t * 0.95);
                        double s = 0.55 * std::sin (twoPi * 220.0 * t)
                                 + 0.35 * std::sin (twoPi * 221.6 * t)
                                 + 0.22 * std::sin (twoPi * 608.0 * t) * std::exp (-t * 0.6)
                                 + 0.10 * std::sin (twoPi * 1165.0 * t) * std::exp (-t * 1.4);
                        sample = (float) (0.28 * env * s);
                        break;
                    }
                    case 1:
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
                    case 2:
                    {
                        double env = std::min (1.0, t / 0.015) * std::exp (-t * 1.05);
                        double s = 0.60 * std::sin (twoPi * 330.0 * t)
                                 + 0.28 * std::sin (twoPi * 660.0 * t) * std::exp (-t * 0.5)
                                 + 0.16 * std::sin (twoPi * 993.0 * t) * std::exp (-t * 1.1)
                                 + 0.08 * std::sin (twoPi * 1324.0 * t) * std::exp (-t * 1.8);
                        sample = (float) (0.27 * env * s);
                        break;
                    }
                    case 3:
                    {
                        double env = std::min (1.0, t / 0.16) * std::exp (-t * 0.72);
                        double s = 0.55 * std::sin (twoPi * 110.0 * t)
                                 + 0.35 * std::sin (twoPi * 165.0 * t)
                                 + 0.25 * std::sin (twoPi * 220.9 * t)
                                 + 0.14 * std::sin (twoPi * 331.5 * t) * std::exp (-t * 0.5);
                        sample = (float) (0.30 * env * s);
                        break;
                    }
                    default:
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

        if (e.position.getDistanceFrom (orbCenter) <= orbRadius * 1.06f)
            triggerOrbToggle();
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        targetMouseX = 0.0f;
        targetMouseY = 0.0f;
        isHoveringOrb = false;
        setMouseCursor (juce::MouseCursor::NormalCursor);
    }

    void paint (juce::Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat();
        float w = bounds.getWidth();
        float h = bounds.getHeight();
        float sphereAreaH = std::max (140.0f, h - 228.0f - 82.0f);

        juce::Point<float> orbCenter;
        float baseOrbRadius = 0.0f;
        getOrbGeometry (orbCenter, baseOrbRadius);

        float clickScale = 1.0f
                         + std::sin (clickPulse * juce::MathConstants<float>::pi) * 0.09f
                         - std::sin (clickPulse * juce::MathConstants<float>::twoPi) * 0.03f;
        float orbRadius = baseOrbRadius * clickScale * (1.0f + hoverAmount * 0.035f);

        bool isRunning = proc.running.load();
        double rem = std::max (0.0, proc.left.load());
        double dur = std::max (1.0, proc.duration());
        float progress = static_cast<float> (std::clamp (rem / dur, 0.0, 1.0));

        float breath = 0.5f + 0.5f * std::sin (timePhase * 0.75f);
        float currentHue = std::fmod (baseHue, 1.0f);

        auto primaryCol   = juce::Colour::fromHSV (currentHue, 0.54f, 0.96f, 1.0f);
        auto secondaryCol = juce::Colour::fromHSV (std::fmod (currentHue + 0.14f, 1.0f), 0.48f, 1.0f, 1.0f);
        lnf.accent = primaryCol;

        juce::ColourGradient bgGrad (
            primaryCol.withMultipliedBrightness (0.24f + 0.04f * breath + 0.05f * clickPulse),
            orbCenter.x + mouseX * 16.0f, orbCenter.y + mouseY * 12.0f,
            juce::Colour (0xff07080b), orbCenter.x, h, true);
        g.setGradientFill (bgGrad);
        g.fillAll();

        float auraR = orbRadius * (1.85f + 0.12f * breath + 0.20f * clickPulse);
        juce::ColourGradient auraGrad (
            primaryCol.withAlpha (0.30f + 0.09f * breath + 0.14f * clickPulse + 0.05f * hoverAmount),
            orbCenter.x, orbCenter.y,
            primaryCol.withAlpha (0.0f), orbCenter.x + auraR, orbCenter.y, true);
        g.setGradientFill (auraGrad);
        g.fillEllipse (orbCenter.x - auraR, orbCenter.y - auraR, auraR * 2.0f, auraR * 2.0f);

        if (rippleActive)
        {
            float ripR = baseOrbRadius * (1.02f + rippleProgress * 1.15f);
            float ripAlpha = (1.0f - rippleProgress) * (1.0f - rippleProgress) * 0.65f;
            float ripStroke = 2.2f * (1.0f - rippleProgress * 0.6f);
            g.setColour (primaryCol.withAlpha (ripAlpha));
            g.drawEllipse (orbCenter.x - ripR, orbCenter.y - ripR, ripR * 2.0f, ripR * 2.0f, ripStroke);
        }

        std::vector<ProjectedPt> backPts, frontPts;
        backPts.reserve (particles.size() / 2 + 8);
        frontPts.reserve (particles.size() / 2 + 8);

        float camYaw   = mouseX * 0.28f;
        float camPitch = mouseY * 0.22f;
        float cosY = std::cos (camYaw),   sinY = std::sin (camYaw);
        float cosP = std::cos (camPitch), sinP = std::sin (camPitch);
        float wavePush = rippleActive ? std::sin (rippleProgress * juce::MathConstants<float>::pi) * 0.18f : 0.0f;

        for (const auto& pt : particles)
        {
            float r = baseOrbRadius * (pt.radiusMult + 0.05f * breath + wavePush);
            float x0 = r * std::cos (pt.phi) * std::cos (pt.theta);
            float y0 = r * std::sin (pt.phi);
            float z0 = r * std::cos (pt.phi) * std::sin (pt.theta);

            float cy = std::cos (pt.orbitTiltX), sy = std::sin (pt.orbitTiltX);
            float y1 = y0 * cy - z0 * sy;
            float z1 = y0 * sy + z0 * cy;

            float x2 = x0 * cosY + z1 * sinY;
            float z2 = -x0 * sinY + z1 * cosY;
            float y2 = y1 * cosP - z2 * sinP;
            float z3 = y1 * sinP + z2 * cosP;

            float persp = (baseOrbRadius * 4.2f) / (baseOrbRadius * 4.2f - z3);
            float sx = orbCenter.x + x2 * persp;
            float sy2 = orbCenter.y + y2 * persp;

            float depthNorm = std::clamp ((z3 / (baseOrbRadius * 2.0f)) * 0.5f + 0.5f, 0.0f, 1.0f);
            float twinkle = 0.45f + 0.55f * (0.5f + 0.5f * std::sin (pt.twinklePh));
            float alpha = (0.12f + 0.62f * depthNorm) * twinkle;
            float sz = pt.size * persp * (0.65f + 0.55f * depthNorm);

            auto col = juce::Colour::fromHSV (
                std::fmod (currentHue + pt.hueOffset + 1.0f, 1.0f), 0.42f, 1.0f, 1.0f);

            ProjectedPt proj { sx, sy2, z3, sz, alpha, col };
            if (z3 < 0.0f) backPts.push_back (proj);
            else           frontPts.push_back (proj);
        }

        auto drawParticles = [&] (const std::vector<ProjectedPt>& list)
        {
            for (const auto& pt : list)
            {
                g.setColour (pt.col.withAlpha (pt.alpha * 0.30f));
                g.fillEllipse (pt.x - pt.size * 2.3f, pt.y - pt.size * 2.3f, pt.size * 4.6f, pt.size * 4.6f);
                g.setColour (juce::Colours::white.withAlpha (pt.alpha));
                g.fillEllipse (pt.x - pt.size * 0.5f, pt.y - pt.size * 0.5f, pt.size, pt.size);
            }
        };

        drawParticles (backPts);

        {
            juce::Graphics::ScopedSaveState state (g);
            juce::Path sphereClip;
            sphereClip.addEllipse (orbCenter.x - orbRadius, orbCenter.y - orbRadius,
                                   orbRadius * 2.0f, orbRadius * 2.0f);
            g.reduceClipRegion (sphereClip);

            float lightX = orbCenter.x - orbRadius * (0.34f - mouseX * 0.14f);
            float lightY = orbCenter.y - orbRadius * (0.36f - mouseY * 0.14f);
            juce::ColourGradient sphereBase (
                primaryCol.withMultipliedBrightness (0.48f + 0.12f * clickPulse), lightX, lightY,
                juce::Colour (0xff06080d), orbCenter.x + orbRadius * 0.95f, orbCenter.y + orbRadius * 0.95f, true);
            g.setGradientFill (sphereBase);
            g.fillPath (sphereClip);

            for (const auto& b : blobs)
            {
                float bx3 = std::cos (b.phi) * std::cos (b.theta);
                float by3 = std::sin (b.phi);
                float bz3 = std::cos (b.phi) * std::sin (b.theta);

                float bx = orbCenter.x + (bx3 + mouseX * 0.12f) * (orbRadius * b.distFactor);
                float by = orbCenter.y + (by3 + mouseY * 0.12f) * (orbRadius * b.distFactor);
                float depthScale = 0.82f + 0.28f * (bz3 * 0.5f + 0.5f);
                float br = orbRadius * b.sizeFactor * depthScale * (0.92f + 0.12f * breath);

                auto blobCol = juce::Colour::fromHSV (
                    std::fmod (currentHue + b.hueOffset, 1.0f), 0.52f, 1.0f, 0.62f * depthScale);

                juce::ColourGradient blobGrad (
                    blobCol, bx, by,
                    blobCol.withAlpha (0.0f), bx + br, by, true);
                g.setGradientFill (blobGrad);
                g.fillEllipse (bx - br, by - br, br * 2.0f, br * 2.0f);
            }

            for (int ringIdx = 0; ringIdx < 2; ++ringIdx)
            {
                float tilt = (ringIdx == 0 ? 0.42f : -0.58f) + 0.18f * std::sin (timePhase * 0.45f + ringIdx);
                float rot  = timePhase * (ringIdx == 0 ? 0.35f : -0.28f) + mouseX * 0.35f;
                float rW   = orbRadius * (0.76f + 0.04f * breath);
                float rH   = orbRadius * std::max (0.16f, std::abs (std::sin (tilt)) * 0.62f);

                juce::Path ring;
                ring.addEllipse (-rW, -rH, rW * 2.0f, rH * 2.0f);
                ring.applyTransform (juce::AffineTransform::rotation (rot).translated (orbCenter.x, orbCenter.y));

                g.setColour (secondaryCol.withAlpha (0.24f + 0.10f * breath + 0.15f * clickPulse));
                g.strokePath (ring, juce::PathStrokeType (1.8f));
            }

            float coreR = orbRadius * (0.48f + 0.06f * breath + 0.12f * clickPulse);
            juce::ColourGradient coreGrad (
                juce::Colours::white.withAlpha (0.72f + 0.18f * clickPulse),
                orbCenter.x - orbRadius * 0.06f, orbCenter.y - orbRadius * 0.08f,
                juce::Colours::white.withAlpha (0.0f), orbCenter.x + coreR, orbCenter.y, true);
            g.setGradientFill (coreGrad);
            g.fillEllipse (orbCenter.x - coreR, orbCenter.y - coreR, coreR * 2.0f, coreR * 2.0f);

            float bounceR = orbRadius * 0.55f;
            float bx = orbCenter.x + orbRadius * 0.45f;
            float by = orbCenter.y + orbRadius * 0.48f;
            juce::ColourGradient bounceGrad (
                secondaryCol.withAlpha (0.45f), bx, by,
                secondaryCol.withAlpha (0.0f), bx - bounceR, by - bounceR, true);
            g.setGradientFill (bounceGrad);
            g.fillEllipse (bx - bounceR, by - bounceR, bounceR * 2.0f, bounceR * 2.0f);

            float specW = orbRadius * 0.44f;
            float specH = orbRadius * 0.22f;
            float specX = orbCenter.x - orbRadius * (0.36f - mouseX * 0.08f);
            float specY = orbCenter.y - orbRadius * (0.40f - mouseY * 0.08f);
            juce::Path spec;
            spec.addEllipse (-specW * 0.5f, -specH * 0.5f, specW, specH);
            spec.applyTransform (juce::AffineTransform::rotation (-0.65f).translated (specX, specY));
            g.setColour (juce::Colours::white.withAlpha (0.34f));
            g.fillPath (spec);

            juce::ColourGradient fresnel (
                juce::Colours::transparentBlack, orbCenter.x, orbCenter.y,
                primaryCol.withAlpha (0.42f + 0.15f * hoverAmount), orbCenter.x + orbRadius, orbCenter.y, true);
            fresnel.addColour (0.76, juce::Colours::transparentBlack);
            g.setGradientFill (fresnel);
            g.fillPath (sphereClip);
        }

        g.setColour (juce::Colours::white.withAlpha (0.32f + 0.35f * resetFlash + 0.18f * hoverAmount));
        g.drawEllipse (orbCenter.x - orbRadius, orbCenter.y - orbRadius,
                       orbRadius * 2.0f, orbRadius * 2.0f, 1.3f);

        juce::Path rimHighlight;
        rimHighlight.addCentredArc (orbCenter.x, orbCenter.y, orbRadius - 1.5f, orbRadius - 1.5f,
                                    0.0f, -1.05f, 0.25f, true);
        g.setColour (juce::Colours::white.withAlpha (0.85f));
        g.strokePath (rimHighlight, juce::PathStrokeType (2.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        if (progress > 0.001f)
        {
            juce::Path progArc;
            progArc.addCentredArc (orbCenter.x, orbCenter.y, orbRadius + 8.0f, orbRadius + 8.0f,
                                   0.0f, 0.0f, juce::MathConstants<float>::twoPi * progress, true);
            g.setColour (primaryCol.withAlpha (isRunning ? 0.80f : 0.38f));
            g.strokePath (progArc, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }

        drawParticles (frontPts);

        int t = std::max (0, (int) std::ceil (rem - 0.001));
        auto timeText = (t >= 3600)
            ? juce::String::formatted ("%02d:%02d:%02d", t / 3600, (t / 60) % 60, t % 60)
            : juce::String::formatted ("%02d:%02d", (t / 60) % 60, t % 60);

        float textTop = sphereAreaH + 2.0f;
        float fontScale = std::clamp (w / 400.0f, 0.92f, 1.35f);

        g.setColour (juce::Colours::white.withAlpha (0.45f));
        g.setFont (juce::Font (juce::FontOptions (11.0f, juce::Font::plain)).withExtraKerningFactor (0.18f));
        g.drawText ("DURATION", 0, (int) textTop, (int) w, 16, juce::Justification::centred);

        g.setColour (t <= 10 && isRunning ? juce::Colour (0xffff7b54) : juce::Colours::white.withAlpha (0.95f));
        g.setFont (juce::Font (juce::FontOptions (36.0f * fontScale, juce::Font::plain)).withExtraKerningFactor (0.04f));
        g.drawText (timeText, 0, (int) (textTop + 14.0f), (int) w, (int) (44.0f * fontScale), juce::Justification::centred);

        float dialY = textTop + 56.0f * fontScale;
        float dialRadius = std::max (160.0f, w * 0.48f);
        auto dialCenter = juce::Point<float> (w * 0.5f, dialY + dialRadius);
        int halfTicks = 10;
        for (int i = -halfTicks; i <= halfTicks; ++i)
        {
            float angle = -juce::MathConstants<float>::halfPi + i * 0.068f;
            bool isCenter = (i == 0);
            float innerR = dialRadius - (isCenter ? 13.0f : 7.5f);
            float outerR = dialRadius;

            float x1 = dialCenter.x + std::cos (angle) * innerR;
            float y1 = dialCenter.y + std::sin (angle) * innerR;
            float x2 = dialCenter.x + std::cos (angle) * outerR;
            float y2 = dialCenter.y + std::sin (angle) * outerR;

            float fade = 1.0f - (std::abs (i) / (float) (halfTicks + 1));
            g.setColour (juce::Colours::white.withAlpha (isCenter ? 0.85f : 0.34f * fade));
            g.drawLine (x1, y1, x2, y2, isCenter ? 1.8f : 1.1f);
        }
    }

    void resized() override
    {
        int w = getWidth();
        int h = getHeight();

        int ctrlW = std::min (w - 44, 420);
        int startX = (w - ctrlW) / 2;
        int bottomY = h - 18;

        int toggleY = bottomY - 26;
        int halfW = (ctrlW - 12) / 2;
        sync.setBounds (startX, toggleY, halfW, 24);
        beep.setBounds (startX + halfW + 12, toggleY, halfW, 24);

        int soundY = toggleY - 38;
        int testW = 68;
        soundBox.setBounds (startX, soundY, ctrlW - testW - 10, 30);
        testSound.setBounds (startX + ctrlW - testW, soundY, testW, 30);

        int btnY = soundY - 46;
        start.setBounds (startX, btnY, halfW, 36);
        reset.setBounds (startX + halfW + 12, btnY, halfW, 36);

        int sliderY = btnY - 62;
        int labelY  = sliderY - 18;
        int gap = 12;
        int colW = (ctrlW - gap * 2) / 3;

        for (int i = 0; i < 3; ++i)
        {
            int x = startX + i * (colW + gap);
            labels[i].setBounds (x, labelY, colW, 16);
            sliders[i].setBounds (x, sliderY, colW, 52);
        }
    }

private:
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using CA = juce::AudioProcessorValueTreeState::ComboBoxAttachment;

    struct OrbBlob
    {
        float theta, phi, speedTheta, speedPhi, distFactor, sizeFactor, hueOffset;
    };

    struct Particle3D
    {
        float theta, phi, orbitTiltX, orbitTiltZ, radiusMult, speed, twinklePh, twinkleSpd, size, hueOffset;
    };

    struct ProjectedPt
    {
        float x, y, z, size, alpha;
        juce::Colour col;
    };

    void getOrbGeometry (juce::Point<float>& center, float& radius) const
    {
        float w = (float) getWidth();
        float h = (float) getHeight();
        float sphereAreaH = std::max (140.0f, h - 228.0f - 82.0f);
        center = { w * 0.5f, sphereAreaH * 0.52f };
        radius = std::clamp (std::min (w * 0.24f, sphereAreaH * 0.36f), 54.0f, 175.0f);
    }

    void triggerOrbToggle()
    {
        proc.toggle();
        clickPulse = 1.0f;
        rippleActive = true;
        rippleProgress = 0.0f;
        updateButtonText();
        repaint();
    }

    void updateButtonText()
    {
        start.setButtonText (ru (proc.running.load() ? "Пауза" : "Старт"));
    }

    void timerCallback() override
    {
        float mult = proc.running.load() ? 1.0f : 0.38f;
        timePhase += 0.022f * mult;
        baseHue   += 0.00038f * mult;

        mouseX += (targetMouseX - mouseX) * 0.06f;
        mouseY += (targetMouseY - mouseY) * 0.06f;
        hoverAmount += ((isHoveringOrb ? 1.0f : 0.0f) - hoverAmount) * 0.10f;

        if (clickPulse > 0.001f) clickPulse *= 0.90f;
        if (resetFlash > 0.001f) resetFlash *= 0.88f;

        if (rippleActive)
        {
            rippleProgress += 0.024f;
            if (rippleProgress >= 1.0f)
            {
                rippleActive = false;
                rippleProgress = 0.0f;
            }
        }

        for (auto& b : blobs)
        {
            b.theta += b.speedTheta * mult;
            b.phi   += b.speedPhi * mult;
        }

        for (auto& pt : particles)
        {
            pt.theta     += pt.speed * mult;
            pt.twinklePh += pt.twinkleSpd * (0.6f + 0.4f * mult);
        }

        updateButtonText();
        repaint();
    }

    TimerProcessor& proc;
    AyawaLookAndFeel lnf;
    std::vector<OrbBlob> blobs;
    std::vector<Particle3D> particles;

    float timePhase = 0.0f;
    float baseHue   = 0.13f;
    float mouseX = 0.0f, mouseY = 0.0f;
    float targetMouseX = 0.0f, targetMouseY = 0.0f;
    float resetFlash = 0.0f;
    float clickPulse = 0.0f;
    float hoverAmount = 0.0f;
    bool isHoveringOrb = false;
    bool rippleActive = false;
    float rippleProgress = 0.0f;

    juce::Slider sliders[3];
    juce::Label labels[3];
    juce::TextButton start, reset, testSound;
    juce::ComboBox soundBox;
    juce::ToggleButton sync, beep;
    std::unique_ptr<SA> attach[3];
    std::unique_ptr<BA> syncAttach, beepAttach;
    std::unique_ptr<CA> soundAttach;
};

juce::AudioProcessorEditor* TimerProcessor::createEditor() { return new TimerEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new TimerProcessor(); }
