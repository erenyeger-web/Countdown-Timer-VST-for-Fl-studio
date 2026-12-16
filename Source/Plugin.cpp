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
        g.setFont (juce::Font (juce::FontOptions (12.5f, juce::Font::plain)));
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

        g.setColour (juce::Colours::white.withAlpha (0.82f));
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
        float ax = width - 15.0f;
        float ay = height * 0.5f - 2.0f;
        arrow.startNewSubPath (ax - 3.5f, ay);
        arrow.lineTo (ax, ay + 4.0f);
        arrow.lineTo (ax + 3.5f, ay);
        g.setColour (juce::Colours::white.withAlpha (0.72f));
        g.strokePath (arrow, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    juce::Font getComboBoxFont (juce::ComboBox&) override
    {
        return juce::Font (juce::FontOptions (12.0f, juce::Font::plain));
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
        g.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::plain)));
        g.drawText (text, area.reduced (12, 0), juce::Justification::centredLeft, true);
    }
};

// Интерактивный блок числа: клик — ввод с клавиатуры, драг вверх/вниз или колесо — плавная прокрутка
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
        editor.setFont (juce::Font (juce::FontOptions (21.0f, juce::Font::plain)));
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
        auto numArea = b.withTrimmedBottom (16.0f).reduced (2.0f);

        float bgAlpha = isDragging ? 0.16f : (isHovered ? 0.10f : 0.04f);
        g.setColour (juce::Colours::white.withAlpha (bgAlpha));
        g.fillRoundedRectangle (numArea, 10.0f);

        g.setColour (isDragging ? accent.withAlpha (0.65f)
                                : juce::Colours::white.withAlpha (isHovered ? 0.28f : 0.10f));
        g.drawRoundedRectangle (numArea, 10.0f, 1.0f);

        if (! editor.isVisible())
        {
            g.setColour (juce::Colours::white.withAlpha (isHovered || isDragging ? 0.98f : 0.86f));
            g.setFont (juce::Font (juce::FontOptions (22.0f, juce::Font::plain)).withExtraKerningFactor (0.04f));
            g.drawText (juce::String::formatted ("%02d", currentVal), numArea, juce::Justification::centred);
        }

        g.setColour (juce::Colours::white.withAlpha (isHovered ? 0.65f : 0.36f));
        g.setFont (juce::Font (juce::FontOptions (9.5f, juce::Font::plain)).withExtraKerningFactor (0.14f));
        g.drawText (title, b.removeFromBottom (14.0f), juce::Justification::centred);
    }

    void resized() override
    {
        editor.setBounds (getLocalBounds().withTrimmedBottom (16).reduced (3));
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

// Кнопка-шестерёнка в правом верхнем углу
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
        auto b = getLocalBounds().toFloat().reduced (2.0f);
        auto c = b.getCentre();

        float bgAlpha = isOpen ? 0.22f : (isDown ? 0.20f : (isHighlighted ? 0.13f : 0.06f));
        g.setColour (juce::Colours::white.withAlpha (bgAlpha));
        g.fillEllipse (b);

        g.setColour (isOpen ? accent.withAlpha (0.75f)
                            : juce::Colours::white.withAlpha (isHighlighted ? 0.42f : 0.18f));
        g.drawEllipse (b, 1.0f);

        // Иконка шестерёнки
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
        g.strokePath (gear, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.drawEllipse (c.x - rHole, c.y - rHole, rHole * 2.0f, rHole * 2.0f, 1.3f);
    }

private:
    bool isOpen = false;
    juce::Colour accent { 0xffe6d28a };
};

// Всплывающая панель настроек (звук, Тест, Только при Play, Сигнал в конце, Сброс)
class SettingsOverlay : public juce::Component
{
public:
    SettingsOverlay (TimerProcessor& p, std::function<void()> onResetClicked)
    {
        soundLabel.setText (ru ("ЗВУК СИГНАЛА"), juce::dontSendNotification);
        soundLabel.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.48f));
        soundLabel.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::plain)).withExtraKerningFactor (0.12f));
        addAndMakeVisible (soundLabel);

        soundBox.addItem (ru ("Поющая чаша"), 1);
        soundBox.addItem (ru ("Хрустальный звон"), 2);
        soundBox.addItem (ru ("Дзен-колокол"), 3);
        soundBox.addItem (ru ("Глубокий гонг"), 4);
        soundBox.addItem (ru ("Классический писк"), 5);
        soundBox.setColour (juce::ComboBox::textColourId, juce::Colours::white.withAlpha (0.92f));
        soundBox.setJustificationType (juce::Justification::centredLeft);
        addAndMakeVisible (soundBox);
        soundAttach = std::make_unique<CA> (p.params, "sound", soundBox);

        testBtn.setButtonText (ru ("Тест"));
        testBtn.onClick = [&p] { p.triggerPreview(); };
        addAndMakeVisible (testBtn);

        syncToggle.setButtonText (ru ("Только при Play"));
        beepToggle.setButtonText (ru ("Сигнал в конце"));
        addAndMakeVisible (syncToggle);
        addAndMakeVisible (beepToggle);
        syncAttach = std::make_unique<BA> (p.params, "sync", syncToggle);
        beepAttach = std::make_unique<BA> (p.params, "beep", beepToggle);

        resetBtn.setButtonText (ru ("Сбросить таймер"));
        resetBtn.onClick = std::move (onResetClicked);
        addAndMakeVisible (resetBtn);
    }

    void setAccent (juce::Colour c) { accent = c; }

    void paint (juce::Graphics& g) override
    {
        auto b = getLocalBounds().toFloat().reduced (1.0f);
        g.setColour (juce::Colour (0xec101218));
        g.fillRoundedRectangle (b, 14.0f);

        g.setColour (accent.withAlpha (0.28f));
        g.drawRoundedRectangle (b, 14.0f, 1.1f);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (14);
        soundLabel.setBounds (r.removeFromTop (14));
        r.removeFromTop (6);

        auto soundRow = r.removeFromTop (28);
        testBtn.setBounds (soundRow.removeFromRight (56));
        soundRow.removeFromRight (8);
        soundBox.setBounds (soundRow);

        r.removeFromTop (12);
        syncToggle.setBounds (r.removeFromTop (24));
        r.removeFromTop (6);
        beepToggle.setBounds (r.removeFromTop (24));
        r.removeFromTop (12);
        resetBtn.setBounds (r.removeFromTop (28));
    }

private:
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using CA = juce::AudioProcessorValueTreeState::ComboBoxAttachment;

    juce::Colour accent { 0xffe6d28a };
    juce::Label soundLabel;
    juce::ComboBox soundBox;
    juce::TextButton testBtn, resetBtn;
    juce::ToggleButton syncToggle, beepToggle;
    std::unique_ptr<CA> soundAttach;
    std::unique_ptr<BA> syncAttach, beepAttach;
};

class TimerEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit TimerEditor (TimerProcessor& p)
        : AudioProcessorEditor (p),
          proc (p),
          settingsOverlay (p, [this] { triggerReset(); })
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
            pt.size       = rng.nextFloat() * 2.1f + 0.7f;
            pt.hueOffset  = (rng.nextFloat() - 0.5f) * 0.18f;
            particles.push_back (pt);
        }

        auto onUnitChange = [this] { proc.reset_(); repaint(); };
        units[0] = std::make_unique<TimeWheelUnit> (p.params.getParameter ("h"), ru ("ЧАСЫ"), 0, 23, onUnitChange);
        units[1] = std::make_unique<TimeWheelUnit> (p.params.getParameter ("m"), ru ("МИН"),  0, 59, onUnitChange);
        units[2] = std::make_unique<TimeWheelUnit> (p.params.getParameter ("s"), ru ("СЕК"),  0, 59, onUnitChange);

        for (int i = 0; i < 3; ++i)
            addAndMakeVisible (*units[i]);

        // Панель настроек и кнопка-шестерёнка добавляются последними, чтобы быть поверх всего
        addChildComponent (settingsOverlay);

        gearButton.onClick = [this]
        {
            bool nextOpen = ! settingsOverlay.isVisible();
            settingsOverlay.setVisible (nextOpen);
            gearButton.setOpenState (nextOpen);
            repaint();
        };
        addAndMakeVisible (gearButton);

        setResizable (true, true);
        setResizeLimits (320, 440, 960, 1100);
        setSize (390, 510);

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

        bool overOrb  = e.position.getDistanceFrom (orbCenter) <= orbRadius * 1.06f;
        bool overDial = getDialArea().contains (e.position);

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
        {
            settingsOverlay.setVisible (false);
            gearButton.setOpenState (false);
        }

        juce::Point<float> orbCenter;
        float orbRadius = 0.0f;
        getOrbGeometry (orbCenter, orbRadius);

        if (e.position.getDistanceFrom (orbCenter) <= orbRadius * 1.06f)
        {
            if (e.mods.isRightButtonDown())
                triggerReset();
            else
                triggerOrbToggle();
            return;
        }

        if (getDialArea().contains (e.position))
        {
            isDraggingDial = true;
            dialStartMinutes = (int) std::round (proc.value ("m")) + (int) std::round (proc.value ("h")) * 60;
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
        dialVisualOffset = dx * 0.0085f;

        int deltaMins = (int) std::round (dx / 14.0f);
        int newTotalMins = std::clamp (dialStartMinutes + deltaMins, 0, 23 * 60 + 59);
        applyTotalMinutes (newTotalMins);
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        isDraggingDial = false;
    }

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
    {
        if (getDialArea().contains (e.position))
        {
            dialWheelAcc += wheel.deltaY * 5.0f;
            int step = (int) std::trunc (dialWheelAcc);
            if (step != 0)
            {
                dialWheelAcc -= (float) step;
                int curTotal = (int) std::round (proc.value ("m")) + (int) std::round (proc.value ("h")) * 60;
                dialVisualOffset += step * 0.06f;
                applyTotalMinutes (std::clamp (curTotal + step, 0, 23 * 60 + 59));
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
        gearButton.setAccent (primaryCol);
        settingsOverlay.setAccent (primaryCol);
        for (int i = 0; i < 3; ++i)
            units[i]->setAccent (primaryCol);

        // 1. Глубокий атмосферный фон
        juce::ColourGradient bgGrad (
            primaryCol.withMultipliedBrightness (0.24f + 0.04f * breath + 0.05f * clickPulse),
            orbCenter.x + mouseX * 18.0f, orbCenter.y + mouseY * 14.0f,
            juce::Colour (0xff07080b), orbCenter.x, h, true);
        g.setGradientFill (bgGrad);
        g.fillAll();

        // 2. Внешняя объёмная аура
        float auraR = orbRadius * (1.85f + 0.12f * breath + 0.20f * clickPulse);
        juce::ColourGradient auraGrad (
            primaryCol.withAlpha (0.30f + 0.09f * breath + 0.14f * clickPulse + 0.05f * hoverAmount),
            orbCenter.x, orbCenter.y,
            primaryCol.withAlpha (0.0f), orbCenter.x + auraR, orbCenter.y, true);
        g.setGradientFill (auraGrad);
        g.fillEllipse (orbCenter.x - auraR, orbCenter.y - auraR, auraR * 2.0f, auraR * 2.0f);

        // 3. Расходящаяся волна при клике
        if (rippleActive)
        {
            float ripR = baseOrbRadius * (1.02f + rippleProgress * 1.15f);
            float ripAlpha = (1.0f - rippleProgress) * (1.0f - rippleProgress) * 0.65f;
            float ripStroke = 2.2f * (1.0f - rippleProgress * 0.6f);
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

        // Форматирование времени для отображения на сфере
        int t = std::max (0, (int) std::ceil (rem - 0.001));
        auto timeText = (t >= 3600)
            ? juce::String::formatted ("%02d:%02d:%02d", t / 3600, (t / 60) % 60, t % 60)
            : juce::String::formatted ("%02d:%02d", (t / 60) % 60, t % 60);

        // 4. 3D-стеклянная сфера + обволакивающие цифры времени внутри
        {
            juce::Graphics::ScopedSaveState state (g);
            juce::Path sphereClip;
            sphereClip.addEllipse (orbCenter.x - orbRadius, orbCenter.y - orbRadius,
                                   orbRadius * 2.0f, orbRadius * 2.0f);
            g.reduceClipRegion (sphereClip);

            float lightX = orbCenter.x - orbRadius * (0.34f - mouseX * 0.14f);
            float lightY = orbCenter.y - orbRadius * (0.36f - mouseY * 0.14f);
            juce::ColourGradient sphereBase (
                primaryCol.withMultipliedBrightness (0.44f + 0.12f * clickPulse), lightX, lightY,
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
                float rW   = orbRadius * (0.78f + 0.04f * breath);
                float rH   = orbRadius * std::max (0.16f, std::abs (std::sin (tilt)) * 0.62f);

                juce::Path ring;
                ring.addEllipse (-rW, -rH, rW * 2.0f, rH * 2.0f);
                ring.applyTransform (juce::AffineTransform::rotation (rot).translated (orbCenter.x, orbCenter.y));

                g.setColour (secondaryCol.withAlpha (0.24f + 0.10f * breath + 0.15f * clickPulse));
                g.strokePath (ring, juce::PathStrokeType (1.8f));
            }

            float coreR = orbRadius * (0.48f + 0.06f * breath + 0.12f * clickPulse);
            juce::ColourGradient coreGrad (
                juce::Colours::white.withAlpha (0.50f + 0.16f * clickPulse),
                orbCenter.x - orbRadius * 0.06f, orbCenter.y - orbRadius * 0.10f,
                juce::Colours::white.withAlpha (0.0f), orbCenter.x + coreR, orbCenter.y, true);
            g.setGradientFill (coreGrad);
            g.fillEllipse (orbCenter.x - coreR, orbCenter.y - coreR, coreR * 2.0f, coreR * 2.0f);

            // Мягкая тёмная вуаль за цифрами для максимальной читаемости
            float contrastR = orbRadius * 0.72f;
            juce::ColourGradient contrastGrad (
                juce::Colours::black.withAlpha (0.34f), orbCenter.x, orbCenter.y,
                juce::Colours::black.withAlpha (0.0f), orbCenter.x + contrastR, orbCenter.y, true);
            g.setGradientFill (contrastGrad);
            g.fillEllipse (orbCenter.x - contrastR, orbCenter.y - contrastR, contrastR * 2.0f, contrastR * 2.0f);

            // ОБВОЛАКИВАЮЩИЕ СФЕРУ ЦИФРЫ ВРЕМЕНИ (3D-проекция на переднюю полусферу)
            drawSphericalTime (g, timeText, orbCenter, orbRadius, primaryCol, t <= 10 && isRunning, isRunning);

            // Подповерхностный рефлекс снизу-справа
            float bounceR = orbRadius * 0.55f;
            float bx = orbCenter.x + orbRadius * 0.45f;
            float by = orbCenter.y + orbRadius * 0.48f;
            juce::ColourGradient bounceGrad (
                secondaryCol.withAlpha (0.42f), bx, by,
                secondaryCol.withAlpha (0.0f), bx - bounceR, by - bounceR, true);
            g.setGradientFill (bounceGrad);
            g.fillEllipse (bx - bounceR, by - bounceR, bounceR * 2.0f, bounceR * 2.0f);

            // Стеклянный блик ПОВЕРХ цифр (создаёт эффект, что время внутри стеклянного шара)
            float specW = orbRadius * 0.46f;
            float specH = orbRadius * 0.22f;
            float specX = orbCenter.x - orbRadius * (0.35f - mouseX * 0.08f);
            float specY = orbCenter.y - orbRadius * (0.42f - mouseY * 0.08f);
            juce::Path spec;
            spec.addEllipse (-specW * 0.5f, -specH * 0.5f, specW, specH);
            spec.applyTransform (juce::AffineTransform::rotation (-0.65f).translated (specX, specY));
            g.setColour (juce::Colours::white.withAlpha (0.30f));
            g.fillPath (spec);

            // Краевое свечение Френеля
            juce::ColourGradient fresnel (
                juce::Colours::transparentBlack, orbCenter.x, orbCenter.y,
                primaryCol.withAlpha (0.45f + 0.15f * hoverAmount), orbCenter.x + orbRadius, orbCenter.y, true);
            fresnel.addColour (0.75, juce::Colours::transparentBlack);
            g.setGradientFill (fresnel);
            g.fillPath (sphereClip);
        }

        // 5. Ободок, блик и дуга прогресса
        g.setColour (juce::Colours::white.withAlpha (0.34f + 0.35f * resetFlash + 0.18f * hoverAmount));
        g.drawEllipse (orbCenter.x - orbRadius, orbCenter.y - orbRadius,
                       orbRadius * 2.0f, orbRadius * 2.0f, 1.35f);

        juce::Path rimHighlight;
        rimHighlight.addCentredArc (orbCenter.x, orbCenter.y, orbRadius - 1.5f, orbRadius - 1.5f,
                                    0.0f, -1.05f, 0.25f, true);
        g.setColour (juce::Colours::white.withAlpha (0.85f));
        g.strokePath (rimHighlight, juce::PathStrokeType (2.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        if (progress > 0.001f)
        {
            juce::Path progArc;
            progArc.addCentredArc (orbCenter.x, orbCenter.y, orbRadius + 9.0f, orbRadius + 9.0f,
                                   0.0f, 0.0f, juce::MathConstants<float>::twoPi * progress, true);
            g.setColour (primaryCol.withAlpha (isRunning ? 0.85f : 0.38f));
            g.strokePath (progArc, juce::PathStrokeType (2.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }

        // 6. Передние 3D-частицы
        drawParticles (frontPts);

        // 7. Двоеточия между ЧАСЫ : МИН : СЕК
        g.setColour (juce::Colours::white.withAlpha (0.32f));
        g.setFont (juce::Font (juce::FontOptions (20.0f, juce::Font::plain)));
        for (int i = 0; i < 2; ++i)
        {
            int x1 = units[i]->getRight();
            int x2 = units[i + 1]->getX();
            int y  = units[i]->getY();
            int uh = units[i]->getHeight() - 16;
            g.drawText (":", x1, y, x2 - x1, uh, juce::Justification::centred);
        }

        // 8. Интерактивная дуговая шкала-колесо внизу (можно крутить мышкой)
        auto dialArea = getDialArea();
        float dialRadius = std::max (190.0f, w * 0.56f);
        auto dialCenter = juce::Point<float> (w * 0.5f, dialArea.getY() + 14.0f + dialRadius);
        float tickStep = 0.064f;
        float fractional = std::fmod (dialVisualOffset, tickStep);
        int halfTicks = 11;

        for (int i = -halfTicks; i <= halfTicks; ++i)
        {
            float angle = -juce::MathConstants<float>::halfPi + i * tickStep + fractional;
            float distFromCenter = std::abs (angle + juce::MathConstants<float>::halfPi) / (halfTicks * tickStep);
            if (distFromCenter > 1.0f) continue;

            bool isMajor = (std::abs (i) % 5 == 0);
            float innerR = dialRadius - (isMajor ? 14.0f : 8.0f);
            float outerR = dialRadius;

            float x1 = dialCenter.x + std::cos (angle) * innerR;
            float y1 = dialCenter.y + std::sin (angle) * innerR;
            float x2 = dialCenter.x + std::cos (angle) * outerR;
            float y2 = dialCenter.y + std::sin (angle) * outerR;

            float fade = 1.0f - distFromCenter;
            float alpha = (isHoveringDial || isDraggingDial ? 0.62f : 0.36f) * fade;
            g.setColour (juce::Colours::white.withAlpha (alpha));
            g.drawLine (x1, y1, x2, y2, isMajor ? 1.7f : 1.1f);
        }

        // Центральный маркер колеса
        g.setColour (primaryCol.withAlpha (isHoveringDial || isDraggingDial ? 0.95f : 0.72f));
        g.drawLine (w * 0.5f, dialArea.getY() + 4.0f, w * 0.5f, dialArea.getY() + 24.0f, 2.2f);
    }

    void resized() override
    {
        int w = getWidth();
        int h = getHeight();

        // Шестерёнка в правом верхнем углу
        gearButton.setBounds (w - 44, 14, 30, 30);

        // Всплывающая панель настроек прямо под шестерёнкой
        int panelW = std::min (238, w - 28);
        int panelH = 186;
        settingsOverlay.setBounds (w - panelW - 14, 50, panelW, panelH);

        // 3 интерактивных блока ЧАСЫ : МИН : СЕК над дуговой шкалой
        int unitW = std::clamp (w / 5, 58, 86);
        int colonGap = 16;
        int totalW = unitW * 3 + colonGap * 2;
        int startX = (w - totalW) / 2;
        int unitY = h - 108;

        for (int i = 0; i < 3; ++i)
            units[i]->setBounds (startX + i * (unitW + colonGap), unitY, unitW, 50);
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

    void drawSphericalTime (juce::Graphics& g, const juce::String& text,
                            juce::Point<float> center, float orbRadius,
                            juce::Colour accent, bool urgent, bool isRunning) const
    {
        int len = text.length();
        if (len == 0) return;

        float fontSize = (len > 5) ? (orbRadius * 0.44f) : (orbRadius * 0.58f);
        auto font = juce::Font (juce::FontOptions (fontSize, juce::Font::bold));
        g.setFont (font);

        float spread = (len > 5) ? 0.68f : 0.56f;
        float mid = (len - 1) * 0.5f;
        juce::Colour mainCol = urgent ? juce::Colour (0xffff8566) : juce::Colours::white;

        for (int i = 0; i < len; ++i)
        {
            juce::String ch = text.substring (i, i + 1);
            float u = (len > 1) ? ((i - mid) / mid) : 0.0f; // -1 .. +1
            float angle = u * spread;

            float sinA = std::sin (angle);
            float cosA = std::cos (angle);

            // Позиция символа на выпуклой 3D-поверхности сферы + параллакс от курсора
            float cx = center.x + sinA * orbRadius * 0.80f + mouseX * orbRadius * 0.14f;
            float cy = center.y + (1.0f - cosA) * orbRadius * 0.18f + mouseY * orbRadius * 0.12f - orbRadius * 0.03f;

            // Перспективное сжатие по краям сферы (эффект обволакивания)
            float scaleX = 0.68f + 0.34f * cosA;
            float scaleY = 0.86f + 0.16f * cosA;
            float tilt   = u * (0.09f + mouseY * 0.08f);
            float depthAlpha = 0.68f + 0.32f * cosA;

            juce::Graphics::ScopedSaveState charState (g);
            auto xf = juce::AffineTransform::scale (scaleX, scaleY)
                          .rotated (tilt)
                          .translated (cx, cy);
            g.addTransform (xf);

            juce::Rectangle<float> box (-fontSize * 0.6f, -fontSize * 0.6f, fontSize * 1.2f, fontSize * 1.2f);

            // Мягкая тень для контраста
            g.setColour (juce::Colours::black.withAlpha (0.45f * depthAlpha));
            g.drawText (ch, box.translated (0.0f, 2.0f), juce::Justification::centred, false);

            // Цветное свечение вокруг цифры
            g.setColour ((urgent ? juce::Colour (0xffff5533) : accent).withAlpha (0.48f * depthAlpha));
            g.drawText (ch, box.translated (0.0f, 0.0f), juce::Justification::centred, false);

            // Чёткое яркое ядро цифры
            g.setColour (mainCol.withAlpha (0.96f * depthAlpha));
            g.drawText (ch, box, juce::Justification::centred, false);
        }

        // Небольшая подпись статуса внутри нижней части сферы
        juce::String status = isRunning ? ru ("ACTIVE") : ru ("TAP TO START");
        g.setFont (juce::Font (juce::FontOptions (std::clamp (orbRadius * 0.115f, 9.0f, 13.0f), juce::Font::plain))
                       .withExtraKerningFactor (0.22f));
        g.setColour (juce::Colours::white.withAlpha (isRunning ? 0.55f : 0.42f));
        g.drawText (status,
                    (int) (center.x - orbRadius),
                    (int) (center.y + orbRadius * 0.34f + mouseY * orbRadius * 0.08f),
                    (int) (orbRadius * 2.0f), 18,
                    juce::Justification::centred);
    }

    juce::Rectangle<float> getDialArea() const
    {
        return { 16.0f, (float) getHeight() - 48.0f, (float) getWidth() - 32.0f, 44.0f };
    }

    void getOrbGeometry (juce::Point<float>& center, float& radius) const
    {
        float w = (float) getWidth();
        float h = (float) getHeight();
        float topAreaH = std::max (190.0f, h - 122.0f);
        center = { w * 0.5f, topAreaH * 0.52f };
        radius = std::clamp (std::min (w * 0.31f, topAreaH * 0.39f), 68.0f, 220.0f);
    }

    void applyTotalMinutes (int totalMins)
    {
        int newH = totalMins / 60;
        int newM = totalMins % 60;
        if (auto* ph = proc.params.getParameter ("h"))
            ph->setValueNotifyingHost (ph->convertTo0to1 ((float) newH));
        if (auto* pm = proc.params.getParameter ("m"))
            pm->setValueNotifyingHost (pm->convertTo0to1 ((float) newM));
        proc.reset_();
    }

    void triggerOrbToggle()
    {
        proc.toggle();
        clickPulse = 1.0f;
        rippleActive = true;
        rippleProgress = 0.0f;
        repaint();
    }

    void triggerReset()
    {
        proc.reset_();
        resetFlash = 1.0f;
        clickPulse = 0.65f;
        repaint();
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
    bool isHoveringDial = false;
    bool isDraggingDial = false;
    bool rippleActive = false;
    float rippleProgress = 0.0f;
    float dialVisualOffset = 0.0f;
    float dialDragStartX = 0.0f;
    float dialWheelAcc = 0.0f;
    int dialStartMinutes = 5;

    std::unique_ptr<TimeWheelUnit> units[3];
    GearButton gearButton;
    SettingsOverlay settingsOverlay;
};

juce::AudioProcessorEditor* TimerProcessor::createEditor() { return new TimerEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new TimerProcessor(); }
