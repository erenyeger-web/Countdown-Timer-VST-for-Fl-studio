#include <juce_audio_utils/juce_audio_utils.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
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
    std::atomic<bool> finishedEvent { false };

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
        soundNames.add (ru ("Пузырь + фанфары"));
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
                 std::make_unique<B> (juce::ParameterID { "top", 1 }, "Always on top", false),
                 std::make_unique<C> (juce::ParameterID { "sound", 1 }, "Sound", soundNames, 0) };
    }

    float value (const char* id) const { return params.getRawParameterValue (id)->load(); }
    double duration() const { return value ("h") * 3600.0 + value ("m") * 60.0 + value ("s"); }

    void reset_()
    {
        running.store (false);
        stopBeep.store (true);
        resetFlag.store (true);
        finishedEvent.store (false);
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
        popPhase = 0.0;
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
                finishedEvent.store (true);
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
                    case 0: // Лопающийся пузырь + победные фанфары
                    {
                        double popEnv = std::min (1.0, t / 0.0025) * std::exp (-t * 42.0);
                        double freq = 175.0 + 1150.0 * (1.0 - std::exp (-t * 58.0));
                        popPhase += twoPi * freq / rate;
                        double popBody = std::sin (popPhase) + 0.35 * std::sin (popPhase * 2.0);

                        noiseState = noiseState * 1664525u + 1013904223u;
                        double white = ((double) (noiseState >> 8) / 8388608.0) - 1.0;
                        double burstEnv = (t < 0.045) ? std::exp (-std::pow ((t - 0.009) / 0.008, 2.0)) : 0.0;

                        auto hornNote = [&] (double start, double dur, double f, double gain) -> double
                        {
                            if (t < start) return 0.0;
                            double dt = t - start;
                            if (dt > dur + 0.7) return 0.0;
                            double atk = std::min (1.0, dt / 0.015);
                            double rel = (dt < dur) ? 1.0 : std::exp (-(dt - dur) * 5.2);
                            double env = atk * rel;
                            double br = 0.62 * std::sin (twoPi * f * dt)
                                      + 0.28 * std::sin (twoPi * f * 2.0 * dt)
                                      + 0.14 * std::sin (twoPi * f * 3.0 * dt) * std::exp (-dt * 1.6)
                                      + 0.06 * std::sin (twoPi * f * 4.0 * dt) * std::exp (-dt * 2.5);
                            return gain * env * br;
                        };

                        double fanfare = hornNote (0.12, 0.12, 523.25, 0.22)
                                       + hornNote (0.25, 0.12, 659.25, 0.23)
                                       + hornNote (0.38, 0.12, 783.99, 0.24)
                                       + hornNote (0.52, 0.85, 1046.50, 0.26)
                                       + hornNote (0.52, 0.85, 659.25, 0.14)
                                       + hornNote (0.52, 0.85, 783.99, 0.14);

                        sample = (float) (0.34 * popEnv * popBody + 0.15 * burstEnv * white + fanfare);
                        break;
                    }
                    case 1:
                    {
                        double env = std::min (1.0, t / 0.045) * std::exp (-t * 0.95);
                        double s = 0.55 * std::sin (twoPi * 220.0 * t)
                                 + 0.35 * std::sin (twoPi * 221.6 * t)
                                 + 0.22 * std::sin (twoPi * 608.0 * t) * std::exp (-t * 0.6)
                                 + 0.10 * std::sin (twoPi * 1165.0 * t) * std::exp (-t * 1.4);
                        sample = (float) (0.28 * env * s);
                        break;
                    }
                    case 2:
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
                    case 3:
                    {
                        double env = std::min (1.0, t / 0.015) * std::exp (-t * 1.05);
                        double s = 0.60 * std::sin (twoPi * 330.0 * t)
                                 + 0.28 * std::sin (twoPi * 660.0 * t) * std::exp (-t * 0.5)
                                 + 0.16 * std::sin (twoPi * 993.0 * t) * std::exp (-t * 1.1)
                                 + 0.08 * std::sin (twoPi * 1324.0 * t) * std::exp (-t * 1.8);
                        sample = (float) (0.27 * env * s);
                        break;
                    }
                    case 4:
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

                sample = std::clamp (sample, -0.50f, 0.50f);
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
        popPhase = 0.0;
        soundDuration = (activeSoundType == 0) ? 2.15
                      : (activeSoundType == 5) ? 3.0
                      : (activeSoundType == 4 ? 4.8 : 4.2);
        soundActive = true;
    }

    double rate = 44100.0;
    bool soundActive = false;
    double soundTime = 0.0;
    double soundDuration = 2.15;
    double popPhase = 0.0;
    uint32_t noiseState = 123456789u;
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
        g.setFont (juce::Font (juce::FontOptions (11.5f, juce::Font::plain)));
        g.setColour (juce::Colours::white.withAlpha (0.92f));
        g.drawFittedText (button.getButtonText(), button.getLocalBounds().reduced (4, 1),
                          juce::Justification::centred, 1);
    }

    void drawToggleButton (juce::Graphics& g, juce::ToggleButton& button,
                           bool isHighlighted, bool) override
    {
        auto b = button.getLocalBounds().toFloat();
        float boxSize = 13.0f;
        juce::Rectangle<float> box (b.getX() + 2.0f, b.getCentreY() - boxSize * 0.5f, boxSize, boxSize);

        g.setColour (juce::Colours::white.withAlpha (isHighlighted ? 0.48f : 0.25f));
        g.drawRoundedRectangle (box, 3.5f, 1.1f);

        if (button.getToggleState())
        {
            g.setColour (accent.withAlpha (0.88f));
            g.fillRoundedRectangle (box.reduced (2.5f), 2.0f);
        }

        g.setColour (juce::Colours::white.withAlpha (0.82f));
        g.setFont (juce::Font (juce::FontOptions (11.5f, juce::Font::plain)));
        g.drawText (button.getButtonText(),
                    (int) (box.getRight() + 7.0f), 0,
                    (int) (b.getWidth() - box.getRight() - 7.0f), (int) b.getHeight(),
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
        float ax = width - 13.0f;
        float ay = height * 0.5f - 2.0f;
        arrow.startNewSubPath (ax - 3.0f, ay);
        arrow.lineTo (ax, ay + 3.5f);
        arrow.lineTo (ax + 3.0f, ay);
        g.setColour (juce::Colours::white.withAlpha (0.72f));
        g.strokePath (arrow, juce::PathStrokeType (1.3f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    juce::Font getComboBoxFont (juce::ComboBox&) override
    {
        return juce::Font (juce::FontOptions (11.5f, juce::Font::plain));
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
        g.setFont (juce::Font (juce::FontOptions (11.5f, juce::Font::plain)));
        g.drawText (text, area.reduced (10, 0), juce::Justification::centredLeft, true);
    }
};

class TimeWheelUnit : public juce::Component
{
public:
    TimeWheelUnit (juce::RangedAudioParameter* param, const juce::String& titleText,
                   int minVal, int maxVal, std::function<void()> onUserChanged)
        : minV (minVal), maxV (maxVal), title (titleText), onChange (std::move (onUserChanged))
    {
        if (param != nullptr)
        {
            attachment = std::make_unique<juce::ParameterAttachment> (
                *param, [this] (float v)
                {
                    currentVal = std::clamp ((int) std::round (v), minV, maxV);
                    repaint();
                });
            attachment->sendInitialUpdate();
        }

        editor.setJustification (juce::Justification::centred);
        editor.setInputRestrictions (2, "0123456789");
        editor.setColour (juce::TextEditor::backgroundColourId, juce::Colour (0xff161922));
        editor.setColour (juce::TextEditor::outlineColourId, juce::Colours::white.withAlpha (0.45f));
        editor.setColour (juce::TextEditor::focusedOutlineColourId, juce::Colours::white.withAlpha (0.80f));
        editor.setColour (juce::TextEditor::textColourId, juce::Colours::white);
        editor.setFont (juce::Font (juce::FontOptions (17.0f, juce::Font::plain)));
        editor.onReturnKey = [this] { commitEditor(); };
        editor.onFocusLost = [this] { commitEditor(); };
        editor.onEscapeKey = [this] { editor.setVisible (false); repaint(); };
        addChildComponent (editor);

        setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
    }

    void setAccent (juce::Colour c) { accent = c; }

    void paint (juce::Graphics& g) override
    {
        auto b = getLocalBounds().toFloat();
        auto numArea = b.withTrimmedBottom (13.0f).reduced (1.5f);

        float bgAlpha = isDragging ? 0.16f : (isHovered ? 0.10f : 0.04f);
        g.setColour (juce::Colours::white.withAlpha (bgAlpha));
        g.fillRoundedRectangle (numArea, 8.0f);

        g.setColour (isDragging ? accent.withAlpha (0.65f)
                                : juce::Colours::white.withAlpha (isHovered ? 0.28f : 0.10f));
        g.drawRoundedRectangle (numArea, 8.0f, 1.0f);

        if (! editor.isVisible())
        {
            float fSize = std::clamp (numArea.getHeight() * 0.64f, 14.0f, 22.0f);
            g.setColour (juce::Colours::white.withAlpha (isHovered || isDragging ? 0.98f : 0.86f));
            g.setFont (juce::Font (juce::FontOptions (fSize, juce::Font::plain)).withExtraKerningFactor (0.04f));
            g.drawText (juce::String::formatted ("%02d", currentVal), numArea, juce::Justification::centred);
        }

        g.setColour (juce::Colours::white.withAlpha (isHovered ? 0.65f : 0.36f));
        g.setFont (juce::Font (juce::FontOptions (8.5f, juce::Font::plain)).withExtraKerningFactor (0.14f));
        g.drawText (title, b.removeFromBottom (12.0f), juce::Justification::centred);
    }

    void resized() override
    {
        editor.setBounds (getLocalBounds().withTrimmedBottom (13).reduced (2));
    }

    void mouseEnter (const juce::MouseEvent&) override { isHovered = true; repaint(); }
    void mouseExit  (const juce::MouseEvent&) override { isHovered = false; repaint(); }

    void mouseDown (const juce::MouseEvent&) override
    {
        dragStartVal = currentVal;
        didDrag = false;
        isDragging = true;
        repaint();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        int dy = -e.getDistanceFromDragStartY();
        if (std::abs (dy) > 4)
        {
            didDrag = true;
            int step = dy / 8;
            setNewValue (dragStartVal + step);
        }
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        isDragging = false;
        if (! didDrag)
        {
            editor.setText (juce::String::formatted ("%02d", currentVal), false);
            editor.setVisible (true);
            editor.grabKeyboardFocus();
            editor.selectAll();
        }
        repaint();
    }

    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) override
    {
        if (editor.isVisible()) return;
        wheelAcc += wheel.deltaY * 4.5f;
        int steps = (int) std::trunc (wheelAcc);
        if (steps != 0)
        {
            wheelAcc -= (float) steps;
            setNewValue (currentVal + steps);
        }
    }

private:
    void setNewValue (int v)
    {
        int clamped = std::clamp (v, minV, maxV);
        if (clamped != currentVal)
        {
            currentVal = clamped;
            if (attachment != nullptr)
                attachment->setValueAsCompleteGesture ((float) clamped);
            if (onChange)
                onChange();
            repaint();
        }
    }

    void commitEditor()
    {
        if (! editor.isVisible()) return;
        int v = editor.getText().getIntValue();
        editor.setVisible (false);
        setNewValue (v);
    }

    int minV = 0, maxV = 59;
    int currentVal = 0;
    int dragStartVal = 0;
    float wheelAcc = 0.0f;
    bool isHovered = false;
    bool isDragging = false;
    bool didDrag = false;
    juce::String title;
    juce::Colour accent { 0xffe6d28a };
    std::function<void()> onChange;
    std::unique_ptr<juce::ParameterAttachment> attachment;
    juce::TextEditor editor;
};

class GearButton : public juce::Button
{
public:
    GearButton() : juce::Button ("Settings")
    {
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    void setOpenState (bool open) { isOpen = open; repaint(); }
    void setAccent (juce::Colour c) { accent = c; }

    void paintButton (juce::Graphics& g, bool isHighlighted, bool isDown) override
    {
        auto b = getLocalBounds().toFloat().reduced (1.5f);
        auto c = b.getCentre();

        float bgAlpha = isOpen ? 0.22f : (isDown ? 0.20f : (isHighlighted ? 0.13f : 0.06f));
        g.setColour (juce::Colours::white.withAlpha (bgAlpha));
        g.fillEllipse (b);

        g.setColour (isOpen ? accent.withAlpha (0.75f)
                            : juce::Colours::white.withAlpha (isHighlighted ? 0.42f : 0.18f));
        g.drawEllipse (b, 1.0f);

        float rOuter = b.getWidth() * 0.29f;
        float rInner = b.getWidth() * 0.18f;
        float rHole  = b.getWidth() * 0.10f;
        float rotOff = isOpen ? 0.35f : 0.0f;

        juce::Path gear;
        const int teeth = 8;
        for (int i = 0; i < teeth * 2; ++i)
        {
            float a = rotOff + i * (juce::MathConstants<float>::pi / (float) teeth);
            float r = (i % 2 == 0) ? rOuter : rInner;
            float x = c.x + std::cos (a) * r;
            float y = c.y + std::sin (a) * r;
            if (i == 0) gear.startNewSubPath (x, y);
            else        gear.lineTo (x, y);
        }
        gear.closeSubPath();

        g.setColour (isOpen ? accent : juce::Colours::white.withAlpha (isHighlighted ? 0.95f : 0.72f));
        g.strokePath (gear, juce::PathStrokeType (1.25f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.drawEllipse (c.x - rHole, c.y - rHole, rHole * 2.0f, rHole * 2.0f, 1.15f);
    }

private:
    bool isOpen = false;
    juce::Colour accent { 0xffe6d28a };
};

class SettingsOverlay : public juce::Component
{
public:
    SettingsOverlay (TimerProcessor& p, std::function<void()> onResetClicked,
                     std::function<void (bool)> onTopChanged)
    {
        soundLabel.setText (ru ("ЗВУК СИГНАЛА"), juce::dontSendNotification);
        soundLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.48f));
        soundLabel.setFont (juce::Font (juce::FontOptions (9.5f, juce::Font::plain)).withExtraKerningFactor (0.12f));
        addAndMakeVisible (soundLabel);

        soundBox.addItem (ru ("Пузырь + фанфары"), 1);
        soundBox.addItem (ru ("Поющая чаша"), 2);
        soundBox.addItem (ru ("Хрустальный звон"), 3);
        soundBox.addItem (ru ("Дзен-колокол"), 4);
        soundBox.addItem (ru ("Глубокий гонг"), 5);
        soundBox.addItem (ru ("Классический писк"), 6);
        soundBox.setColour (juce::ComboBox::textColourId, juce::Colours::white.withAlpha (0.92f));
        soundBox.setJustificationType (juce::Justification::centredLeft);
        addAndMakeVisible (soundBox);
        soundAttach = std::make_unique<CA> (p.params, "sound", soundBox);

        testBtn.setButtonText (ru ("Тест"));
        testBtn.onClick = [&p] { p.triggerPreview(); };
        addAndMakeVisible (testBtn);

        syncToggle.setButtonText (ru ("Только при Play"));
        beepToggle.setButtonText (ru ("Сигнал в конце"));
        topToggle.setButtonText (ru ("Поверх всех окон"));
        topToggle.onClick = [this, cb = std::move (onTopChanged)]
        {
            if (cb) cb (topToggle.getToggleState());
        };

        addAndMakeVisible (syncToggle);
        addAndMakeVisible (beepToggle);
        addAndMakeVisible (topToggle);

        syncAttach = std::make_unique<BA> (p.params, "sync", syncToggle);
        beepAttach = std::make_unique<BA> (p.params, "beep", beepToggle);
        topAttach  = std::make_unique<BA> (p.params, "top", topToggle);

        resetBtn.setButtonText (ru ("Сбросить таймер"));
        resetBtn.onClick = std::move (onResetClicked);
        addAndMakeVisible (resetBtn);
    }

    void setAccent (juce::Colour c) { accent = c; }

    void paint (juce::Graphics& g) override
    {
        auto b = getLocalBounds().toFloat().reduced (1.0f);
        g.setColour (juce::Colour (0xf0101218));
        g.fillRoundedRectangle (b, 12.0f);

        g.setColour (accent.withAlpha (0.28f));
        g.drawRoundedRectangle (b, 12.0f, 1.1f);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (11);
        soundLabel.setBounds (r.removeFromTop (13));
        r.removeFromTop (5);

        auto soundRow = r.removeFromTop (24);
        testBtn.setBounds (soundRow.removeFromRight (46));
        soundRow.removeFromRight (6);
        soundBox.setBounds (soundRow);

        r.removeFromTop (8);
        syncToggle.setBounds (r.removeFromTop (20));
        r.removeFromTop (4);
        beepToggle.setBounds (r.removeFromTop (20));
        r.removeFromTop (4);
        topToggle.setBounds (r.removeFromTop (20));
        r.removeFromTop (8);
        resetBtn.setBounds (r.removeFromTop (24));
    }

private:
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using CA = juce::AudioProcessorValueTreeState::ComboBoxAttachment;

    juce::Colour accent { 0xffe6d28a };
    juce::Label soundLabel;
    juce::ComboBox soundBox;
    juce::TextButton testBtn, resetBtn;
    juce::ToggleButton syncToggle, beepToggle, topToggle;
    std::unique_ptr<CA> soundAttach;
    std::unique_ptr<BA> syncAttach, beepAttach, topAttach;
};

class TimerEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit TimerEditor (TimerProcessor& p)
        : AudioProcessorEditor (p),
          proc (p),
          settingsOverlay (p,
                           [this] { triggerReset(); },
                           [this] (bool onTop) { applyAlwaysOnTop (onTop); })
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

        particles.reserve (145);
        for (int i = 0; i < 145; ++i)
        {
            Particle3D pt;
            pt.theta      = rng.nextFloat() * juce::MathConstants<float>::twoPi;
            pt.phi        = std::acos (2.0f * rng.nextFloat() - 1.0f) - juce::MathConstants<float>::halfPi;
            pt.orbitTiltX = (rng.nextFloat() - 0.5f) * 1.25f;
            pt.orbitTiltZ = (rng.nextFloat() - 0.5f) * 1.25f;
            pt.radiusMult = 1.08f + std::pow (rng.nextFloat(), 1.3f) * 0.96f;
            pt.speed      = (rng.nextFloat() * 0.0045f + 0.0010f) * (rng.nextBool() ? 1.0f : -1.0f);
            pt.twinklePh  = rng.nextFloat() * juce::MathConstants<float>::twoPi;
            pt.twinkleSpd = rng.nextFloat() * 0.028f + 0.008f;
            pt.size       = rng.nextFloat() * 1.8f + 0.6f;
            pt.hueOffset  = (rng.nextFloat() - 0.5f) * 0.18f;
            particles.push_back (pt);
        }

        auto onUnitChange = [this] { triggerReset(); };
        units[0] = std::make_unique<TimeWheelUnit> (p.params.getParameter ("h"), ru ("ЧАСЫ"), 0, 23, onUnitChange);
        units[1] = std::make_unique<TimeWheelUnit> (p.params.getParameter ("m"), ru ("МИН"),  0, 59, onUnitChange);
        units[2] = std::make_unique<TimeWheelUnit> (p.params.getParameter ("s"), ru ("СЕК"),  0, 59, onUnitChange);

        for (int i = 0; i < 3; ++i)
            addAndMakeVisible (*units[i]);

        addChildComponent (settingsOverlay);

        gearButton.onClick = [this]
        {
            setSettingsOpen (! settingsOverlay.isVisible());
        };
        addAndMakeVisible (gearButton);

        // Режим «только сфера» по умолчанию (160x160), можно сжать до 130x130 или растянуть
        setResizable (true, true);
        setResizeLimits (130, 130, 800, 960);
        setSize (160, 160);

        startTimerHz (60);
    }

    ~TimerEditor() override
    {
        setLookAndFeel (nullptr);
    }

    void parentHierarchyChanged() override
    {
        applyAlwaysOnTop (proc.value ("top") > 0.5f);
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

        bool overOrb  = e.position.getDistanceFrom (orbCenter) <= orbRadius * 1.06f;
        bool overDial = (! isCompactMode()) && getDialArea().contains (e.position);

        if (overOrb != isHoveringOrb || overDial != isHoveringDial)
        {
            isHoveringOrb  = overOrb;
            isHoveringDial = overDial;

            if (overOrb)       setMouseCursor (juce::MouseCursor::PointingHandCursor);
            else if (overDial) setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
            else               setMouseCursor (juce::MouseCursor::NormalCursor);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (settingsOverlay.isVisible() && ! settingsOverlay.getBounds().contains (e.getPosition()))
            setSettingsOpen (false);

        juce::Point<float> orbCenter;
        float orbRadius = 0.0f;
        getOrbGeometry (orbCenter, orbRadius);

        if (e.position.getDistanceFrom (orbCenter) <= orbRadius * 1.06f)
        {
            if (isBurst || e.mods.isRightButtonDown())
                triggerReset();
            else
                triggerOrbToggle();
            return;
        }

        if (! isCompactMode() && getDialArea().contains (e.position))
        {
            isDraggingDial = true;
            dialStartSeconds = getCurrentTotalSeconds();
            dialDragStartX = e.position.x;
        }
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        juce::Point<float> orbCenter;
        float orbRadius = 0.0f;
        getOrbGeometry (orbCenter, orbRadius);

        if (e.position.getDistanceFrom (orbCenter) <= orbRadius * 1.06f)
            triggerReset();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! isDraggingDial) return;

        float dx = e.position.x - dialDragStartX;
        dialVisualOffset = dx * 0.011f;

        int deltaSecs = (int) std::round (dx / 2.2f);
        int newTotalSecs = std::clamp (dialStartSeconds + deltaSecs, 0, 23 * 3600 + 59 * 60 + 59);
        applyTotalSeconds (newTotalSecs);
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        isDraggingDial = false;
    }

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
    {
        if (! isCompactMode() && getDialArea().contains (e.position))
        {
            dialWheelAcc += wheel.deltaY * 5.0f;
            int step = (int) std::trunc (dialWheelAcc);
            if (step != 0)
            {
                dialWheelAcc -= (float) step;
                int curTotal = getCurrentTotalSeconds();
                dialVisualOffset += step * 0.06f;
                applyTotalSeconds (std::clamp (curTotal + step * 5, 0, 23 * 3600 + 59 * 60 + 59));
            }
            return;
        }

        // В компактном режиме колесо мыши прямо над сферой меняет время (по 10 сек)
        if (isCompactMode() && ! proc.running.load())
        {
            dialWheelAcc += wheel.deltaY * 4.0f;
            int step = (int) std::trunc (dialWheelAcc);
            if (step != 0)
            {
                dialWheelAcc -= (float) step;
                int curTotal = getCurrentTotalSeconds();
                applyTotalSeconds (std::clamp (curTotal + step * 10, 0, 23 * 3600 + 59 * 60 + 59));
            }
        }
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        targetMouseX = 0.0f;
        targetMouseY = 0.0f;
        isHoveringOrb = false;
        isHoveringDial = false;
        setMouseCursor (juce::MouseCursor::NormalCursor);
    }

    void paint (juce::Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat();
        float w = bounds.getWidth();
        float h = bounds.getHeight();
        bool compact = isCompactMode();

        juce::Point<float> orbCenter;
        float baseOrbRadius = 0.0f;
        getOrbGeometry (orbCenter, baseOrbRadius);

        float clickScale = 1.0f
                         + std::sin (clickPulse * juce::MathConstants<float>::pi) * 0.09f
                         - std::sin (clickPulse * juce::MathConstants<float>::twoPi) * 0.03f;
        float orbRadius = baseOrbRadius * clickScale * (1.0f + hoverAmount * 0.035f) * reformScale;

        bool isRunning = proc.running.load();
        double rem = std::max (0.0, proc.left.load());
        double dur = std::max (1.0, proc.duration());
        float progress = static_cast<float> (std::clamp (rem / dur, 0.0, 1.0));

        float breath = 0.5f + 0.5f * std::sin (timePhase * 0.75f);
        float currentHue = std::fmod (baseHue, 1.0f);

        auto primaryCol   = juce::Colour::fromHSV (currentHue, 0.54f, 0.96f, 1.0f);
        auto secondaryCol = juce::Colour::fromHSV (std::fmod (currentHue + 0.14f, 1.0f), 0.48f, 1.0f, 1.0f);
        lnf.accent = primaryCol;
        gearButton.setAccent (primaryCol);
        settingsOverlay.setAccent (primaryCol);
        for (int i = 0; i < 3; ++i)
            units[i]->setAccent (primaryCol);

        // 1. Фон
        float burstFlash = isBurst ? std::max (0.0f, 1.0f - burstProgress * 5.0f) : 0.0f;
        juce::ColourGradient bgGrad (
            primaryCol.withMultipliedBrightness (0.24f + 0.04f * breath + 0.05f * clickPulse + 0.25f * burstFlash),
            orbCenter.x + mouseX * 12.0f, orbCenter.y + mouseY * 10.0f,
            juce::Colour (0xff07080b), orbCenter.x, h, true);
        g.setGradientFill (bgGrad);
        g.fillAll();

        // 2. Внешняя аура
        float auraScale = isBurst ? (1.15f + 0.45f * burstFlash) : (1.78f + 0.12f * breath + 0.20f * clickPulse);
        float auraR = baseOrbRadius * auraScale;
        float auraAlpha = isBurst ? (0.14f + 0.35f * burstFlash) : (0.30f + 0.09f * breath + 0.14f * clickPulse + 0.05f * hoverAmount);
        juce::ColourGradient auraGrad (
            primaryCol.withAlpha (auraAlpha), orbCenter.x, orbCenter.y,
            primaryCol.withAlpha (0.0f), orbCenter.x + auraR, orbCenter.y, true);
        g.setGradientFill (auraGrad);
        g.fillEllipse (orbCenter.x - auraR, orbCenter.y - auraR, auraR * 2.0f, auraR * 2.0f);

        // 3. Расходящаяся волна при клике
        if (rippleActive)
        {
            float ripR = baseOrbRadius * (1.02f + rippleProgress * 1.15f);
            float ripAlpha = (1.0f - rippleProgress) * (1.0f - rippleProgress) * 0.65f;
            float ripStroke = 1.9f * (1.0f - rippleProgress * 0.6f);
            g.setColour (primaryCol.withAlpha (ripAlpha));
            g.drawEllipse (orbCenter.x - ripR, orbCenter.y - ripR, ripR * 2.0f, ripR * 2.0f, ripStroke);
        }

        // Проекция 3D-частиц
        std::vector<ProjectedPt> backPts, frontPts;
        backPts.reserve (particles.size() / 2 + 8);
        frontPts.reserve (particles.size() / 2 + 8);

        float camYaw   = mouseX * 0.28f;
        float camPitch = mouseY * 0.22f;
        float cosY = std::cos (camYaw),   sinY = std::sin (camYaw);
        float cosP = std::cos (camPitch), sinP = std::sin (camPitch);
        float wavePush = rippleActive ? std::sin (rippleProgress * juce::MathConstants<float>::pi) * 0.18f : 0.0f;
        float burstPush = isBurst ? (std::sin (std::min (1.0f, burstProgress * 1.6f) * juce::MathConstants<float>::halfPi) * 0.42f) : 0.0f;
        float ptSizeScale = std::clamp (baseOrbRadius / 80.0f, 0.55f, 1.35f);

        for (const auto& pt : particles)
        {
            float r = baseOrbRadius * (pt.radiusMult + 0.05f * breath + wavePush + burstPush);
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
            float sz = pt.size * ptSizeScale * persp * (0.62f + 0.52f * depthNorm);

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
                g.fillEllipse (pt.x - pt.size * 2.2f, pt.y - pt.size * 2.2f, pt.size * 4.4f, pt.size * 4.4f);
                g.setColour (juce::Colours::white.withAlpha (pt.alpha));
                g.fillEllipse (pt.x - pt.size * 0.5f, pt.y - pt.size * 0.5f, pt.size, pt.size);
            }
        };

        drawParticles (backPts);

        int t = std::max (0, (int) std::ceil (rem - 0.001));
        auto timeText = (t >= 3600)
            ? juce::String::formatted ("%02d:%02d:%02d", t / 3600, (t / 60) % 60, t % 60)
            : juce::String::formatted ("%02d:%02d", (t / 60) % 60, t % 60);

        // 4. 3D-сфера или взрыв пузыря
        if (! isBurst || burstProgress < 0.14f)
        {
            float popExpand = isBurst ? (1.0f + burstProgress * 2.2f) : 1.0f;
            float sphereAlpha = isBurst ? std::max (0.0f, 1.0f - burstProgress / 0.14f) : 1.0f;
            float drawR = orbRadius * popExpand;

            juce::Graphics::ScopedSaveState state (g);
            g.setOpacity (sphereAlpha);

            juce::Path sphereClip;
            sphereClip.addEllipse (orbCenter.x - drawR, orbCenter.y - drawR, drawR * 2.0f, drawR * 2.0f);
            g.reduceClipRegion (sphereClip);

            float lightX = orbCenter.x - drawR * (0.34f - mouseX * 0.14f);
            float lightY = orbCenter.y - drawR * (0.36f - mouseY * 0.14f);
            juce::ColourGradient sphereBase (
                primaryCol.withMultipliedBrightness (0.44f + 0.12f * clickPulse), lightX, lightY,
                juce::Colour (0xff06080d), orbCenter.x + drawR * 0.95f, orbCenter.y + drawR * 0.95f, true);
            g.setGradientFill (sphereBase);
            g.fillPath (sphereClip);

            for (const auto& b : blobs)
            {
                float bx3 = std::cos (b.phi) * std::cos (b.theta);
                float by3 = std::sin (b.phi);
                float bz3 = std::cos (b.phi) * std::sin (b.theta);

                float bx = orbCenter.x + (bx3 + mouseX * 0.12f) * (drawR * b.distFactor);
                float by = orbCenter.y + (by3 + mouseY * 0.12f) * (drawR * b.distFactor);
                float depthScale = 0.82f + 0.28f * (bz3 * 0.5f + 0.5f);
                float br = drawR * b.sizeFactor * depthScale * (0.92f + 0.12f * breath);

                auto blobCol = juce::Colour::fromHSV (
                    std::fmod (currentHue + b.hueOffset, 1.0f), 0.52f, 1.0f, 0.56f * depthScale);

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
                float rW   = drawR * (0.78f + 0.04f * breath);
                float rH   = drawR * std::max (0.16f, std::abs (std::sin (tilt)) * 0.62f);

                juce::Path ring;
                ring.addEllipse (-rW, -rH, rW * 2.0f, rH * 2.0f);
                ring.applyTransform (juce::AffineTransform::rotation (rot).translated (orbCenter.x, orbCenter.y));

                g.setColour (secondaryCol.withAlpha (0.24f + 0.10f * breath + 0.15f * clickPulse));
                g.strokePath (ring, juce::PathStrokeType (1.5f));
            }

            float coreR = drawR * (0.48f + 0.06f * breath + 0.12f * clickPulse);
            juce::ColourGradient coreGrad (
                juce::Colours::white.withAlpha (0.50f + 0.16f * clickPulse),
                orbCenter.x - drawR * 0.06f, orbCenter.y - drawR * 0.10f,
                juce::Colours::white.withAlpha (0.0f), orbCenter.x + coreR, orbCenter.y, true);
            g.setGradientFill (coreGrad);
            g.fillEllipse (orbCenter.x - coreR, orbCenter.y - coreR, coreR * 2.0f, coreR * 2.0f);

            float contrastR = drawR * 0.74f;
            juce::ColourGradient contrastGrad (
                juce::Colours::black.withAlpha (0.36f), orbCenter.x, orbCenter.y,
                juce::Colours::black.withAlpha (0.0f), orbCenter.x + contrastR, orbCenter.y, true);
            g.setGradientFill (contrastGrad);
            g.fillEllipse (orbCenter.x - contrastR, orbCenter.y - contrastR, contrastR * 2.0f, contrastR * 2.0f);

            drawSphericalTime (g, timeText, orbCenter, drawR, primaryCol, t <= 10 && isRunning, isRunning);

            float bounceR = drawR * 0.55f;
            float bx = orbCenter.x + drawR * 0.45f;
            float by = orbCenter.y + drawR * 0.48f;
            juce::ColourGradient bounceGrad (
                secondaryCol.withAlpha (0.42f), bx, by,
                secondaryCol.withAlpha (0.0f), bx - bounceR, by - bounceR, true);
            g.setGradientFill (bounceGrad);
            g.fillEllipse (bx - bounceR, by - bounceR, bounceR * 2.0f, bounceR * 2.0f);

            float specW = drawR * 0.46f;
            float specH = drawR * 0.22f;
            float specX = orbCenter.x - drawR * (0.35f - mouseX * 0.08f);
            float specY = orbCenter.y - drawR * (0.42f - mouseY * 0.08f);
            juce::Path spec;
            spec.addEllipse (-specW * 0.5f, -specH * 0.5f, specW, specH);
            spec.applyTransform (juce::AffineTransform::rotation (-0.65f).translated (specX, specY));
            g.setColour (juce::Colours::white.withAlpha (0.28f));
            g.fillPath (spec);

            juce::ColourGradient fresnel (
                juce::Colours::transparentBlack, orbCenter.x, orbCenter.y,
                primaryCol.withAlpha (0.45f + 0.15f * hoverAmount), orbCenter.x + drawR, orbCenter.y, true);
            fresnel.addColour (0.75, juce::Colours::transparentBlack);
            g.setGradientFill (fresnel);
            g.fillPath (sphereClip);
        }

        if (! isBurst)
        {
            g.setColour (juce::Colours::white.withAlpha (0.34f + 0.35f * resetFlash + 0.18f * hoverAmount));
            g.drawEllipse (orbCenter.x - orbRadius, orbCenter.y - orbRadius,
                           orbRadius * 2.0f, orbRadius * 2.0f, 1.2f);

            juce::Path rimHighlight;
            rimHighlight.addCentredArc (orbCenter.x, orbCenter.y, orbRadius - 1.5f, orbRadius - 1.5f,
                                        0.0f, -1.05f, 0.25f, true);
            g.setColour (juce::Colours::white.withAlpha (0.85f));
            g.strokePath (rimHighlight, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

            if (progress > 0.001f)
            {
                juce::Path progArc;
                progArc.addCentredArc (orbCenter.x, orbCenter.y, orbRadius + 6.5f, orbRadius + 6.5f,
                                       0.0f, 0.0f, juce::MathConstants<float>::twoPi * progress, true);
                g.setColour (primaryCol.withAlpha (isRunning ? 0.85f : 0.38f));
                g.strokePath (progArc, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }
        }
        else
        {
            for (int rIdx = 0; rIdx < 2; ++rIdx)
            {
                float delay = rIdx * 0.10f;
                float p = std::clamp ((burstProgress - delay) / (1.0f - delay), 0.0f, 1.0f);
                if (p > 0.0f && p < 1.0f)
                {
                    float rr = baseOrbRadius * (1.0f + p * (1.65f + rIdx * 0.35f));
                    float ra = (1.0f - p) * (1.0f - p) * (rIdx == 0 ? 0.85f : 0.45f);
                    g.setColour ((rIdx == 0 ? juce::Colours::white : primaryCol).withAlpha (ra));
                    g.drawEllipse (orbCenter.x - rr, orbCenter.y - rr, rr * 2.0f, rr * 2.0f, 2.4f * (1.0f - p * 0.7f));
                }
            }

            for (const auto& d : burstDrops)
            {
                if (d.life <= 0.01f) continue;
                float dx = orbCenter.x + d.x * baseOrbRadius;
                float dy = orbCenter.y + d.y * baseOrbRadius;
                float ds = d.size * ptSizeScale * (0.4f + 0.6f * d.life);
                auto dc = juce::Colour::fromHSV (std::fmod (currentHue + d.hueOffset + 1.0f, 1.0f), 0.45f, 1.0f, 1.0f);

                g.setColour (dc.withAlpha (d.life * 0.35f));
                g.fillEllipse (dx - ds * 2.2f, dy - ds * 2.2f, ds * 4.4f, ds * 4.4f);
                g.setColour (juce::Colours::white.withAlpha (d.life * 0.92f));
                g.fillEllipse (dx - ds * 0.5f, dy - ds * 0.5f, ds, ds);
            }

            float doneAlpha = std::clamp ((burstProgress - 0.15f) * 2.2f, 0.0f, 1.0f);
            if (doneAlpha > 0.01f)
            {
                g.setColour (juce::Colours::white.withAlpha (0.85f * doneAlpha));
                g.setFont (juce::Font (juce::FontOptions (baseOrbRadius * 0.38f, juce::Font::bold)));
                g.drawText ("00:00",
                            (int) (orbCenter.x - baseOrbRadius), (int) (orbCenter.y - baseOrbRadius * 0.28f),
                            (int) (baseOrbRadius * 2.0f), (int) (baseOrbRadius * 0.48f),
                            juce::Justification::centred);

                g.setColour (primaryCol.withAlpha (0.72f * doneAlpha));
                g.setFont (juce::Font (juce::FontOptions (std::clamp (baseOrbRadius * 0.13f, 8.0f, 12.0f), juce::Font::plain))
                               .withExtraKerningFactor (0.16f));
                g.drawText ("RESET",
                            (int) (orbCenter.x - baseOrbRadius), (int) (orbCenter.y + baseOrbRadius * 0.22f),
                            (int) (baseOrbRadius * 2.0f), 16,
                            juce::Justification::centred);
            }
        }

        drawParticles (frontPts);

        // В расширенном режиме рисуем двоеточия и нижнее колесо
        if (! compact)
        {
            g.setColour (juce::Colours::white.withAlpha (0.32f));
            g.setFont (juce::Font (juce::FontOptions (16.0f, juce::Font::plain)));
            for (int i = 0; i < 2; ++i)
            {
                int x1 = units[i]->getRight();
                int x2 = units[i + 1]->getX();
                int y  = units[i]->getY();
                int uh = units[i]->getHeight() - 13;
                g.drawText (":", x1, y, x2 - x1, uh, juce::Justification::centred);
            }

            auto dialArea = getDialArea();
            float dialRadius = std::max (150.0f, w * 0.56f);
            auto dialCenter = juce::Point<float> (w * 0.5f, dialArea.getY() + 11.0f + dialRadius);
            float tickStep = 0.068f;
            float fractional = std::fmod (dialVisualOffset, tickStep);
            int halfTicks = 10;

            for (int i = -halfTicks; i <= halfTicks; ++i)
            {
                float angle = -juce::MathConstants<float>::halfPi + i * tickStep + fractional;
                float distFromCenter = std::abs (angle + juce::MathConstants<float>::halfPi) / (halfTicks * tickStep);
                if (distFromCenter > 1.0f) continue;

                bool isMajor = (std::abs (i) % 5 == 0);
                float innerR = dialRadius - (isMajor ? 12.0f : 6.5f);
                float outerR = dialRadius;

                float x1 = dialCenter.x + std::cos (angle) * innerR;
                float y1 = dialCenter.y + std::sin (angle) * innerR;
                float x2 = dialCenter.x + std::cos (angle) * outerR;
                float y2 = dialCenter.y + std::sin (angle) * outerR;

                float fade = 1.0f - distFromCenter;
                float alpha = (isHoveringDial || isDraggingDial ? 0.62f : 0.36f) * fade;
                g.setColour (juce::Colours::white.withAlpha (alpha));
                g.drawLine (x1, y1, x2, y2, isMajor ? 1.6f : 1.0f);
            }

            g.setColour (primaryCol.withAlpha (isHoveringDial || isDraggingDial ? 0.95f : 0.72f));
            g.drawLine (w * 0.5f, dialArea.getY() + 3.0f, w * 0.5f, dialArea.getY() + 20.0f, 2.0f);
        }
    }

    void resized() override
    {
        int w = getWidth();
        int h = getHeight();
        bool compact = isCompactMode();

        int gearSz = compact ? 22 : 26;
        gearButton.setBounds (w - gearSz - 8, 8, gearSz, gearSz);

        int panelW = std::min (222, w - 16);
        int panelH = 180;
        settingsOverlay.setBounds (w - panelW - 8, gearButton.getBottom() + 6, panelW, panelH);

        for (int i = 0; i < 3; ++i)
            units[i]->setVisible (! compact);

        if (! compact)
        {
            int unitW = std::clamp (w / 4 - 12, 46, 78);
            int colonGap = 12;
            int totalW = unitW * 3 + colonGap * 2;
            int startX = (w - totalW) / 2;
            int unitY = h - 84;

            for (int i = 0; i < 3; ++i)
                units[i]->setBounds (startX + i * (unitW + colonGap), unitY, unitW, 40);
        }
    }

private:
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

    struct BurstDrop
    {
        float x, y, vx, vy, size, life, decay, hueOffset;
    };

    bool isCompactMode() const
    {
        return getHeight() < 250 || getWidth() < 210;
    }

    void applyAlwaysOnTop (bool onTop)
    {
        if (auto* top = getTopLevelComponent())
            top->setAlwaysOnTop (onTop);
    }

    void setSettingsOpen (bool open)
    {
        if (open == settingsOverlay.isVisible())
            return;

        if (open)
        {
            if (getWidth() < 240 || getHeight() < 228)
            {
                savedBeforeSettingsW = getWidth();
                savedBeforeSettingsH = getHeight();
                expandedForSettings = true;
                setSize (std::max (getWidth(), 240), std::max (getHeight(), 228));
            }
            settingsOverlay.setVisible (true);
            gearButton.setOpenState (true);
        }
        else
        {
            settingsOverlay.setVisible (false);
            gearButton.setOpenState (false);
            if (expandedForSettings)
            {
                expandedForSettings = false;
                setSize (savedBeforeSettingsW, savedBeforeSettingsH);
            }
        }
        repaint();
    }

    void drawSphericalTime (juce::Graphics& g, const juce::String& text,
                            juce::Point<float> center, float orbRadius,
                            juce::Colour accent, bool urgent, bool isRunning) const
    {
        int len = text.length();
        if (len == 0) return;

        float fontSize = (len > 5) ? (orbRadius * 0.29f) : (orbRadius * 0.39f);
        auto font = juce::Font (juce::FontOptions (fontSize, juce::Font::bold));
        g.setFont (font);

        float spread = (len > 5) ? 0.94f : 0.80f;
        float mid = (len - 1) * 0.5f;
        juce::Colour mainCol = urgent ? juce::Colour (0xffff8566) : juce::Colours::white;

        for (int i = 0; i < len; ++i)
        {
            juce::String ch = text.substring (i, i + 1);
            float u = (len > 1) ? ((i - mid) / mid) : 0.0f;
            float angle = u * spread;

            float sinA = std::sin (angle);
            float cosA = std::cos (angle);

            float cx = center.x + sinA * orbRadius * 0.85f + mouseX * orbRadius * 0.13f;
            float cy = center.y + (1.0f - cosA) * orbRadius * 0.15f + mouseY * orbRadius * 0.11f - orbRadius * 0.03f;

            float scaleX = 0.72f + 0.30f * cosA;
            float scaleY = 0.88f + 0.14f * cosA;
            float tilt   = u * (0.08f + mouseY * 0.07f);
            float depthAlpha = 0.72f + 0.28f * cosA;

            juce::Graphics::ScopedSaveState charState (g);
            auto xf = juce::AffineTransform::scale (scaleX, scaleY)
                          .rotated (tilt)
                          .translated (cx, cy);
            g.addTransform (xf);

            juce::Rectangle<float> box (-fontSize * 0.65f, -fontSize * 0.65f, fontSize * 1.3f, fontSize * 1.3f);

            g.setColour (juce::Colours::black.withAlpha (0.45f * depthAlpha));
            g.drawText (ch, box.translated (0.0f, 1.5f), juce::Justification::centred, false);

            g.setColour ((urgent ? juce::Colour (0xffff5533) : accent).withAlpha (0.46f * depthAlpha));
            g.drawText (ch, box, juce::Justification::centred, false);

            g.setColour (mainCol.withAlpha (0.96f * depthAlpha));
            g.drawText (ch, box, juce::Justification::centred, false);
        }

        if (orbRadius >= 46.0f)
        {
            juce::String status = isRunning ? ru ("ACTIVE") : ru ("TAP");
            g.setFont (juce::Font (juce::FontOptions (std::clamp (orbRadius * 0.125f, 7.5f, 12.0f), juce::Font::plain))
                           .withExtraKerningFactor (0.20f));
            g.setColour (juce::Colours::white.withAlpha (isRunning ? 0.55f : 0.42f));
            g.drawText (status,
                        (int) (center.x - orbRadius),
                        (int) (center.y + orbRadius * 0.32f + mouseY * orbRadius * 0.07f),
                        (int) (orbRadius * 2.0f), 14,
                        juce::Justification::centred);
        }
    }

    juce::Rectangle<float> getDialArea() const
    {
        return { 12.0f, (float) getHeight() - 38.0f, (float) getWidth() - 24.0f, 34.0f };
    }

    void getOrbGeometry (juce::Point<float>& center, float& radius) const
    {
        float w = (float) getWidth();
        float h = (float) getHeight();

        if (isCompactMode())
        {
            center = { w * 0.5f, h * 0.52f };
            radius = std::clamp (std::min (w, h) * 0.36f, 40.0f, 120.0f);
        }
        else
        {
            float topAreaH = std::max (130.0f, h - 94.0f);
            center = { w * 0.5f, topAreaH * 0.52f };
            radius = std::clamp (std::min (w * 0.31f, topAreaH * 0.39f), 46.0f, 200.0f);
        }
    }

    int getCurrentTotalSeconds() const
    {
        return (int) std::round (proc.value ("h")) * 3600
             + (int) std::round (proc.value ("m")) * 60
             + (int) std::round (proc.value ("s"));
    }

    void applyTotalSeconds (int totalSecs)
    {
        int newH = totalSecs / 3600;
        int newM = (totalSecs / 60) % 60;
        int newS = totalSecs % 60;

        if (auto* ph = proc.params.getParameter ("h"))
            ph->setValueNotifyingHost (ph->convertTo0to1 ((float) newH));
        if (auto* pm = proc.params.getParameter ("m"))
            pm->setValueNotifyingHost (pm->convertTo0to1 ((float) newM));
        if (auto* ps = proc.params.getParameter ("s"))
            ps->setValueNotifyingHost (ps->convertTo0to1 ((float) newS));

        triggerReset();
    }

    void triggerOrbToggle()
    {
        proc.toggle();
        clickPulse = 1.0f;
        rippleActive = true;
        rippleProgress = 0.0f;
        repaint();
    }

    void triggerBurst()
    {
        isBurst = true;
        burstProgress = 0.0f;
        burstDrops.clear();
        burstDrops.reserve (64);

        auto& rng = juce::Random::getSystemRandom();
        for (int i = 0; i < 64; ++i)
        {
            float a = rng.nextFloat() * juce::MathConstants<float>::twoPi;
            float r0 = 0.65f + rng.nextFloat() * 0.38f;
            float spd = 0.025f + rng.nextFloat() * 0.065f;

            BurstDrop d;
            d.x         = std::cos (a) * r0;
            d.y         = std::sin (a) * r0;
            d.vx        = std::cos (a) * spd;
            d.vy        = std::sin (a) * spd;
            d.size      = 1.6f + rng.nextFloat() * 3.8f;
            d.life      = 1.0f;
            d.decay     = 0.012f + rng.nextFloat() * 0.016f;
            d.hueOffset = (rng.nextFloat() - 0.5f) * 0.18f;
            burstDrops.push_back (d);
        }
    }

    void triggerReset()
    {
        bool wasBurst = isBurst;
        isBurst = false;
        burstDrops.clear();
        if (wasBurst)
            reformScale = 0.15f;

        proc.reset_();
        resetFlash = 1.0f;
        clickPulse = 0.65f;
        repaint();
    }

    void timerCallback() override
    {
        if (proc.finishedEvent.exchange (false))
            triggerBurst();

        float mult = proc.running.load() ? 1.0f : 0.38f;
        timePhase += 0.022f * mult;
        baseHue   += 0.00038f * mult;

        mouseX += (targetMouseX - mouseX) * 0.06f;
        mouseY += (targetMouseY - mouseY) * 0.06f;
        hoverAmount += ((isHoveringOrb ? 1.0f : 0.0f) - hoverAmount) * 0.10f;
        reformScale += (1.0f - reformScale) * 0.12f;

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

        if (isBurst)
        {
            burstProgress = std::min (1.0f, burstProgress + 0.018f);
            for (auto& d : burstDrops)
            {
                d.x    += d.vx;
                d.y    += d.vy;
                d.vx   *= 0.955f;
                d.vy   *= 0.955f;
                d.vy   += 0.0008f;
                d.life  = std::max (0.0f, d.life - d.decay);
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

        repaint();
    }

    TimerProcessor& proc;
    AyawaLookAndFeel lnf;
    std::vector<OrbBlob> blobs;
    std::vector<Particle3D> particles;
    std::vector<BurstDrop> burstDrops;

    float timePhase = 0.0f;
    float baseHue   = 0.13f;
    float mouseX = 0.0f, mouseY = 0.0f;
    float targetMouseX = 0.0f, targetMouseY = 0.0f;
    float resetFlash = 0.0f;
    float clickPulse = 0.0f;
    float hoverAmount = 0.0f;
    float reformScale = 1.0f;
    bool isHoveringOrb = false;
    bool isHoveringDial = false;
    bool isDraggingDial = false;
    bool rippleActive = false;
    float rippleProgress = 0.0f;
    bool isBurst = false;
    float burstProgress = 0.0f;
    float dialVisualOffset = 0.0f;
    float dialDragStartX = 0.0f;
    float dialWheelAcc = 0.0f;
    int dialStartSeconds = 300;

    bool expandedForSettings = false;
    int savedBeforeSettingsW = 160;
    int savedBeforeSettingsH = 160;

    std::unique_ptr<TimeWheelUnit> units[3];
    GearButton gearButton;
    SettingsOverlay settingsOverlay;
};

juce::AudioProcessorEditor* TimerProcessor::createEditor() { return new TimerEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new TimerProcessor(); }
