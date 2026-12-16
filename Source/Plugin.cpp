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

// Минималистичный стиль кнопок и переключателей
class AyawaLookAndFeel : public juce::LookAndFeel_V4
{
public:
    juce::Colour accent { 0xffe6d28a };

    void drawButtonBackground (juce::Graphics& g, juce::Button& button,
                               const juce::Colour&, bool isHighlighted, bool isDown) override
    {
        auto b = button.getLocalBounds().toFloat().reduced (1.0f);
        float radius = b.getHeight() * 0.5f;

        float bgAlpha = isDown ? 0.24f : (isHighlighted ? 0.16f : 0.09f);
        g.setColour (juce::Colours::white.withAlpha (bgAlpha));
        g.fillRoundedRectangle (b, radius);

        g.setColour (juce::Colours::white.withAlpha (isHighlighted ? 0.45f : 0.22f));
        g.drawRoundedRectangle (b, radius, 1.0f);
    }

    void drawButtonText (juce::Graphics& g, juce::TextButton& button, bool, bool) override
    {
        g.setFont (juce::Font (juce::FontOptions (13.5f, juce::Font::plain)));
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

        g.setColour (juce::Colours::white.withAlpha (isHighlighted ? 0.45f : 0.25f));
        g.drawRoundedRectangle (box, 4.0f, 1.2f);

        if (button.getToggleState())
        {
            g.setColour (accent.withAlpha (0.85f));
            g.fillRoundedRectangle (box.reduced (3.0f), 2.5f);
        }

        g.setColour (juce::Colours::white.withAlpha (0.72f));
        g.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::plain)));
        g.drawText (button.getButtonText(),
                    (int) (box.getRight() + 8.0f), 0,
                    (int) (b.getWidth() - box.getRight() - 8.0f), (int) b.getHeight(),
                    juce::Justification::centredLeft, true);
    }
};

class TimerEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit TimerEditor (TimerProcessor& p) : AudioProcessorEditor (p), proc (p)
    {
        setLookAndFeel (&lnf);

        auto& rng = juce::Random::getSystemRandom();

        // Внутренние сгустки света внутри сферы
        for (int i = 0; i < 4; ++i)
        {
            OrbBlob b;
            b.angle      = rng.nextFloat() * juce::MathConstants<float>::twoPi;
            b.speed      = (rng.nextFloat() * 0.008f + 0.004f) * (i % 2 == 0 ? 1.0f : -1.0f);
            b.distFactor = rng.nextFloat() * 0.28f + 0.10f;
            b.sizeFactor = rng.nextFloat() * 0.35f + 0.40f;
            b.hueOffset  = i * 0.07f;
            blobs.push_back (b);
        }

        // Медленные медитативные частицы вокруг сферы
        for (int i = 0; i < 38; ++i)
        {
            Particle pt;
            pt.angle      = rng.nextFloat() * juce::MathConstants<float>::twoPi;
            pt.radiusMult = 1.06f + rng.nextFloat() * 0.48f;
            pt.speed      = (rng.nextFloat() * 0.004f + 0.0012f) * (rng.nextBool() ? 1.0f : -1.0f);
            pt.phase      = rng.nextFloat() * juce::MathConstants<float>::twoPi;
            pt.size       = rng.nextFloat() * 2.2f + 0.9f;
            particles.push_back (pt);
        }

        const char* ids[]   = { "h", "m", "s" };
        const char* names[] = { "ЧАСЫ", "МИН", "СЕК" };

        for (int i = 0; i < 3; ++i)
        {
            sliders[i].setSliderStyle (juce::Slider::IncDecButtons);
            sliders[i].setTextBoxStyle (juce::Slider::TextBoxAbove, false, 78, 24);
            sliders[i].setColour (juce::Slider::textBoxTextColourId, juce::Colours::white.withAlpha (0.9f));
            sliders[i].setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::white.withAlpha (0.12f));
            sliders[i].setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::white.withAlpha (0.05f));
            addAndMakeVisible (sliders[i]);
            attach[i] = std::make_unique<SA> (p.params, ids[i], sliders[i]);
            sliders[i].onValueChange = [this] { proc.reset_(); };

            labels[i].setText (ru (names[i]), juce::dontSendNotification);
            labels[i].setJustificationType (juce::Justification::centred);
            labels[i].setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.45f));
            labels[i].setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::plain)));
            addAndMakeVisible (labels[i]);
        }

        start.onClick = [this] { proc.toggle(); updateButtonText(); };
        reset.setButtonText (ru ("Сброс"));
        reset.onClick = [this] { proc.reset_(); updateButtonText(); };
        sync.setButtonText (ru ("Только при Play"));
        beep.setButtonText (ru ("Сигнал в конце"));

        for (auto* c : { (juce::Component*) &start, (juce::Component*) &reset,
                         (juce::Component*) &sync, (juce::Component*) &beep })
            addAndMakeVisible (c);

        syncAttach = std::make_unique<BA> (p.params, "sync", sync);
        beepAttach = std::make_unique<BA> (p.params, "beep", beep);

        setSize (380, 530);
        updateButtonText();
        startTimerHz (60);
    }

    ~TimerEditor() override
    {
        setLookAndFeel (nullptr);
    }

    void paint (juce::Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat();
        auto orbCenter = juce::Point<float> (bounds.getCentreX(), 145.0f);
        float orbRadius = 86.0f;

        bool isRunning = proc.running.load();
        double rem = std::max (0.0, proc.left.load());
        double dur = std::max (1.0, proc.duration());
        float progress = static_cast<float> (std::clamp (rem / dur, 0.0, 1.0));

        float breath = 0.5f + 0.5f * std::sin (timePhase * 0.9f);
        float currentHue = std::fmod (baseHue, 1.0f);

        auto primaryCol   = juce::Colour::fromHSV (currentHue, 0.52f, 0.96f, 1.0f);
        auto secondaryCol = juce::Colour::fromHSV (std::fmod (currentHue + 0.12f, 1.0f), 0.42f, 1.0f, 1.0f);
        lnf.accent = primaryCol;

        // 1. Глубокий атмосферный фон с переливом от сферы
        juce::ColourGradient bgGrad (
            primaryCol.withMultipliedBrightness (0.26f), orbCenter.x, orbCenter.y,
            juce::Colour (0xff0a0b0e), orbCenter.x, bounds.getBottom(), true);
        g.setGradientFill (bgGrad);
        g.fillAll();

        // 2. Внешнее свечение (аура)
        float auraR = orbRadius * (1.62f + 0.08f * breath);
        juce::ColourGradient auraGrad (
            primaryCol.withAlpha (0.34f + 0.08f * breath), orbCenter.x, orbCenter.y,
            primaryCol.withAlpha (0.0f), orbCenter.x + auraR, orbCenter.y, true);
        g.setGradientFill (auraGrad);
        g.fillEllipse (orbCenter.x - auraR, orbCenter.y - auraR, auraR * 2.0f, auraR * 2.0f);

        // 3. Орбитальные частицы
        for (const auto& pt : particles)
        {
            float r = orbRadius * (pt.radiusMult + 0.04f * std::sin (pt.phase));
            float x = orbCenter.x + std::cos (pt.angle) * r;
            float y = orbCenter.y + std::sin (pt.angle) * r;
            float a = 0.16f + 0.36f * (0.5f + 0.5f * std::sin (pt.phase * 1.4f));

            g.setColour (secondaryCol.withAlpha (a * 0.38f));
            g.fillEllipse (x - pt.size * 2.0f, y - pt.size * 2.0f, pt.size * 4.0f, pt.size * 4.0f);
            g.setColour (juce::Colours::white.withAlpha (a));
            g.fillEllipse (x - pt.size * 0.5f, y - pt.size * 0.5f, pt.size, pt.size);
        }

        // 4. Стеклянная сфера с жидким светом внутри
        {
            juce::Graphics::ScopedSaveState state (g);
            juce::Path sphereClip;
            sphereClip.addEllipse (orbCenter.x - orbRadius, orbCenter.y - orbRadius,
                                   orbRadius * 2.0f, orbRadius * 2.0f);
            g.reduceClipRegion (sphereClip);

            g.setColour (primaryCol.withMultipliedBrightness (0.20f));
            g.fillPath (sphereClip);

            for (const auto& b : blobs)
            {
                float bx = orbCenter.x + std::cos (b.angle) * (orbRadius * b.distFactor);
                float by = orbCenter.y + std::sin (b.angle * 1.25f) * (orbRadius * b.distFactor);
                float br = orbRadius * b.sizeFactor * (0.92f + 0.12f * breath);

                auto blobCol = juce::Colour::fromHSV (
                    std::fmod (currentHue + b.hueOffset, 1.0f), 0.48f, 1.0f, 0.72f);

                juce::ColourGradient blobGrad (
                    blobCol, bx, by,
                    blobCol.withAlpha (0.0f), bx + br, by, true);
                g.setGradientFill (blobGrad);
                g.fillEllipse (bx - br, by - br, br * 2.0f, br * 2.0f);
            }

            float coreR = orbRadius * (0.50f + 0.05f * breath);
            juce::ColourGradient coreGrad (
                juce::Colours::white.withAlpha (0.76f), orbCenter.x, orbCenter.y - orbRadius * 0.08f,
                juce::Colours::white.withAlpha (0.0f), orbCenter.x + coreR, orbCenter.y, true);
            g.setGradientFill (coreGrad);
            g.fillEllipse (orbCenter.x - coreR, orbCenter.y - coreR, coreR * 2.0f, coreR * 2.0f);
        }

        // 5. Стеклянный ободок, блики и дуга прогресса
        g.setColour (juce::Colours::white.withAlpha (0.30f));
        g.drawEllipse (orbCenter.x - orbRadius, orbCenter.y - orbRadius,
                       orbRadius * 2.0f, orbRadius * 2.0f, 1.2f);

        juce::Path rimHighlight;
        rimHighlight.addCentredArc (orbCenter.x, orbCenter.y, orbRadius - 1.5f, orbRadius - 1.5f,
                                    0.0f, -0.85f, 0.30f, true);
        g.setColour (juce::Colours::white.withAlpha (0.85f));
        g.strokePath (rimHighlight, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        if (progress > 0.001f)
        {
            juce::Path progArc;
            progArc.addCentredArc (orbCenter.x, orbCenter.y, orbRadius + 7.0f, orbRadius + 7.0f,
                                   0.0f, 0.0f, juce::MathConstants<float>::twoPi * progress, true);
            g.setColour (primaryCol.withAlpha (isRunning ? 0.75f : 0.35f));
            g.strokePath (progArc, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }

        // 6. Текст DURATION и оставшееся время
        int t = (int) std::ceil (rem - 0.001);
        t = std::max (0, t);
        auto timeText = (t >= 3600)
            ? juce::String::formatted ("%02d:%02d:%02d", t / 3600, (t / 60) % 60, t % 60)
            : juce::String::formatted ("%02d:%02d", (t / 60) % 60, t % 60);

        g.setColour (juce::Colours::white.withAlpha (0.45f));
        g.setFont (juce::Font (juce::FontOptions (11.0f, juce::Font::plain)).withExtraKerningFactor (0.18f));
        g.drawText ("DURATION", 0, 250, getWidth(), 16, juce::Justification::centred);

        g.setColour (t <= 10 && isRunning ? juce::Colour (0xffff7b54) : juce::Colours::white.withAlpha (0.95f));
        g.setFont (juce::Font (juce::FontOptions (36.0f, juce::Font::plain)).withExtraKerningFactor (0.04f));
        g.drawText (timeText, 0, 266, getWidth(), 42, juce::Justification::centred);

        // 7. Дуговая шкала-колесо под временем (как на референсе)
        float dialRadius = 185.0f;
        auto dialCenter = juce::Point<float> (bounds.getCentreX(), 316.0f + dialRadius);
        int halfTicks = 9;
        for (int i = -halfTicks; i <= halfTicks; ++i)
        {
            float angle = -juce::MathConstants<float>::halfPi + i * 0.072f;
            bool isCenter = (i == 0);
            float innerR = dialRadius - (isCenter ? 14.0f : 8.0f);
            float outerR = dialRadius;

            float x1 = dialCenter.x + std::cos (angle) * innerR;
            float y1 = dialCenter.y + std::sin (angle) * innerR;
            float x2 = dialCenter.x + std::cos (angle) * outerR;
            float y2 = dialCenter.y + std::sin (angle) * outerR;

            float fade = 1.0f - (std::abs (i) / (float) (halfTicks + 1));
            g.setColour (juce::Colours::white.withAlpha (isCenter ? 0.85f : 0.35f * fade));
            g.drawLine (x1, y1, x2, y2, isCenter ? 1.8f : 1.1f);
        }
    }

    void resized() override
    {
        int startX = 32;
        int colW = 96;
        int gap = 14;

        for (int i = 0; i < 3; ++i)
        {
            int x = startX + i * (colW + gap);
            labels[i].setBounds (x, 344, colW, 16);
            sliders[i].setBounds (x, 362, colW, 52);
        }

        start.setBounds (32, 430, 152, 38);
        reset.setBounds (196, 430, 152, 38);
        sync.setBounds (32, 482, 158, 28);
        beep.setBounds (196, 482, 158, 28);
    }

private:
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;

    struct OrbBlob  { float angle, speed, distFactor, sizeFactor, hueOffset; };
    struct Particle { float angle, radiusMult, speed, phase, size; };

    void updateButtonText()
    {
        start.setButtonText (ru (proc.running.load() ? "Пауза" : "Старт"));
    }

    void timerCallback() override
    {
        float mult = proc.running.load() ? 1.0f : 0.32f;
        timePhase += 0.025f * mult;
        baseHue   += 0.00045f * mult;

        for (auto& b : blobs)     b.angle += b.speed * mult;
        for (auto& pt : particles) { pt.angle += pt.speed * mult; pt.phase += 0.02f * mult; }

        updateButtonText();
        repaint();
    }

    TimerProcessor& proc;
    AyawaLookAndFeel lnf;
    std::vector<OrbBlob> blobs;
    std::vector<Particle> particles;
    float timePhase = 0.0f;
    float baseHue   = 0.13f;

    juce::Slider sliders[3];
    juce::Label labels[3];
    juce::TextButton start, reset;
    juce::ToggleButton sync, beep;
    std::unique_ptr<SA> attach[3];
    std::unique_ptr<BA> syncAttach, beepAttach;
};

juce::AudioProcessorEditor* TimerProcessor::createEditor() { return new TimerEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new TimerProcessor(); }
