// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/VoicePanel.h"
#include "gui/MathInput.h"

#include "gui/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#ifdef BITDIGGER_WITH_AUDIO
#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSink>
#include <QIODevice>
#include <QMediaDevices>
#include <atomic>
#endif

#include <algorithm>
#include <cmath>

namespace bd {

namespace {
/// At most this many samples are decoded (all channels): 64 Mi samples = 128 MiB, over 2 hours at 8 kHz.
constexpr std::uint64_t kMaxSamples = std::uint64_t{64} << 20;
} // namespace

// ---- waveform ------------------------------------------------------------------------------------------

class WaveformView : public QWidget {
public:
    explicit WaveformView(QWidget* parent) : QWidget(parent) {
        setMinimumHeight(56);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        setCursor(Qt::PointingHandCursor);
        setToolTip(tr("Click to play from there"));
    }
    std::function<void(std::uint64_t frame)> onSeek;

    void setAudio(const AudioData& audio) {
        // Envelope: min / max of every bucket, all channels mixed.
        constexpr std::size_t kBuckets = 4096;
        m_frames = audio.frames();
        m_min.assign(kBuckets, 0);
        m_max.assign(kBuckets, 0);
        if (m_frames > 0) {
            for (std::uint64_t f = 0; f < m_frames; ++f) {
                const auto b = static_cast<std::size_t>(f * kBuckets / m_frames);
                for (unsigned c = 0; c < audio.channels; ++c) {
                    const std::int16_t v = audio.samples[f * audio.channels + c];
                    m_min[b] = std::min(m_min[b], v);
                    m_max[b] = std::max(m_max[b], v);
                }
            }
        }
        m_position = 0;
        update();
    }
    void setPosition(std::uint64_t frame) {
        m_position = frame;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        const QColor base = palette().color(QPalette::Base);
        p.fillRect(rect(), base);
        const int h = height(), w = width(), mid = h / 2;
        p.setPen(palette().color(QPalette::Mid));
        p.drawLine(0, mid, w, mid);
        if (m_frames == 0) {
            p.setPen(palette().color(QPalette::PlaceholderText));
            p.drawText(rect(), Qt::AlignCenter, tr("Press Play to decode and play"));
            return;
        }
        p.setPen(accentColor());
        const std::size_t n = m_min.size();
        for (int x = 0; x < w; ++x) {
            const std::size_t b0 = static_cast<std::size_t>(x) * n / static_cast<std::size_t>(w);
            const std::size_t b1 = std::max(b0 + 1, static_cast<std::size_t>(x + 1) * n / static_cast<std::size_t>(w));
            int lo = 0, hi = 0;
            for (std::size_t b = b0; b < b1 && b < n; ++b) {
                lo = std::min<int>(lo, m_min[b]);
                hi = std::max<int>(hi, m_max[b]);
            }
            p.drawLine(x, mid - hi * (h / 2 - 1) / 32768, x, mid - lo * (h / 2 - 1) / 32768);
        }
        const int px = static_cast<int>(static_cast<double>(m_position) / static_cast<double>(m_frames) * w);
        p.setPen(QPen(palette().color(QPalette::Text), 1));
        p.drawLine(px, 0, px, h);
    }
    void mousePressEvent(QMouseEvent* e) override {
        if (m_frames > 0 && onSeek) {
            const double t = std::clamp(e->position().x() / std::max(1, width()), 0.0, 1.0);
            onSeek(static_cast<std::uint64_t>(t * static_cast<double>(m_frames - 1)));
        }
    }

private:
    std::uint64_t m_frames = 0;
    std::uint64_t m_position = 0;
    std::vector<std::int16_t> m_min, m_max;
};

// ---- player --------------------------------------------------------------------------------------------

#ifdef BITDIGGER_WITH_AUDIO
/// Feeds 16-bit samples to the audio sink.
class PcmDevice : public QIODevice {
public:
    PcmDevice(std::shared_ptr<const AudioData> audio, std::uint64_t startFrame, bool loop, QObject* parent)
        : QIODevice(parent), m_audio(std::move(audio)), m_loop(loop) {
        m_pos = std::min<std::uint64_t>(startFrame * m_audio->channels * 2, m_audio->samples.size() * 2);
    }
    void setLoop(bool loop) { m_loop = loop; }
    bool finished() const { return !m_loop && m_pos >= m_audio->samples.size() * 2; }
    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override {
        const std::uint64_t total = m_audio->samples.size() * 2;
        return static_cast<qint64>(m_loop ? (std::uint64_t{1} << 20) : total - std::min<std::uint64_t>(m_pos, total)) +
               QIODevice::bytesAvailable();
    }

protected:
    qint64 readData(char* data, qint64 maxSize) override {
        const std::uint64_t total = m_audio->samples.size() * 2;
        const auto* bytes = reinterpret_cast<const char*>(m_audio->samples.data());
        qint64 done = 0;
        while (done < maxSize && total > 0) {
            if (m_pos >= total) {
                if (!m_loop) break;
                m_pos = 0;
            }
            const auto n = static_cast<qint64>(std::min<std::uint64_t>(static_cast<std::uint64_t>(maxSize - done), total - m_pos));
            std::copy(bytes + m_pos, bytes + m_pos + static_cast<std::uint64_t>(n), data + done);
            m_pos += static_cast<std::uint64_t>(n);
            done += n;
        }
        return done;
    }
    qint64 writeData(const char*, qint64) override { return -1; }

private:
    std::shared_ptr<const AudioData> m_audio;
    std::uint64_t m_pos = 0;
    bool m_loop;
};
#endif

class AudioPlayer {
public:
    explicit AudioPlayer(QObject* owner) : m_owner(owner) {}
    ~AudioPlayer() { stop(); }

    static bool available() {
#ifdef BITDIGGER_WITH_AUDIO
        return !QMediaDevices::defaultAudioOutput().isNull();
#else
        return false;
#endif
    }

    /// Plays `audio` from `frame` (in frames of `audio`). Returns an error message, or empty.
    QString start(const AudioData& audio, std::uint64_t frame, double volume, bool loop, std::function<void()> finished) {
        stop();
#ifdef BITDIGGER_WITH_AUDIO
        const QAudioDevice device = QMediaDevices::defaultAudioOutput();
        if (device.isNull()) return QObject::tr("No audio output device");
        QAudioFormat fmt;
        fmt.setSampleRate(static_cast<int>(audio.sampleRate));
        fmt.setChannelCount(static_cast<int>(audio.channels));
        fmt.setSampleFormat(QAudioFormat::Int16);
        auto played = std::make_shared<AudioData>();
        if (device.isFormatSupported(fmt)) {
            *played = audio;
        } else { // e.g. 8000 Hz on a device that only takes 48000 Hz
            const int rate = device.preferredFormat().sampleRate();
            *played = resample(audio, static_cast<unsigned>(rate > 0 ? rate : 48000));
            fmt.setSampleRate(static_cast<int>(played->sampleRate));
            if (!device.isFormatSupported(fmt)) return QObject::tr("The audio device does not take %1 channel(s)").arg(audio.channels);
        }
        m_ratio = static_cast<double>(audio.sampleRate) / played->sampleRate;
        m_frames = audio.frames();
        m_loop = loop;
        const auto startFrame = static_cast<std::uint64_t>(static_cast<double>(frame) / m_ratio);
        m_startFrame = frame;
        m_sink = new QAudioSink(device, fmt); // no parent: its destructor runs events, so never inside ours
        m_sink->setVolume(volume);
        m_device = new PcmDevice(played, startFrame, loop, m_sink);
        m_device->open(QIODevice::ReadOnly);
        QObject::connect(m_sink, &QAudioSink::stateChanged, m_owner, [this, finished](QAudio::State state) {
            if ((state == QAudio::IdleState || state == QAudio::StoppedState) && m_sink && m_device && m_device->finished()) {
                stop();
                finished();
            }
        });
        m_sink->start(m_device);
        if (m_sink->error() != QAudio::NoError) {
            stop();
            return QObject::tr("The audio device could not be opened");
        }
        return {};
#else
        (void)audio, (void)frame, (void)volume, (void)loop, (void)finished;
        return QObject::tr("This build of BitDigger has no audio output (Qt Multimedia was not found when it was built). "
                           "Save a WAV file and play it with another program.");
#endif
    }
    void stop() {
#ifdef BITDIGGER_WITH_AUDIO
        if (m_sink) {
            QAudioSink* sink = std::exchange(m_sink, nullptr);
            QObject::disconnect(sink, nullptr, m_owner, nullptr);
            sink->stop();
            sink->deleteLater();
            m_device = nullptr;
        }
#endif
    }
    bool active() const {
#ifdef BITDIGGER_WITH_AUDIO
        return m_sink != nullptr;
#else
        return false;
#endif
    }
    bool paused() const {
#ifdef BITDIGGER_WITH_AUDIO
        return m_sink && m_sink->state() == QAudio::SuspendedState;
#else
        return false;
#endif
    }
    void pause() {
#ifdef BITDIGGER_WITH_AUDIO
        if (m_sink) m_sink->suspend();
#endif
    }
    void resume() {
#ifdef BITDIGGER_WITH_AUDIO
        if (m_sink) m_sink->resume();
#endif
    }
    void setVolume(double v) {
#ifdef BITDIGGER_WITH_AUDIO
        if (m_sink) m_sink->setVolume(v);
#else
        (void)v;
#endif
    }
    void setLoop(bool loop) {
        m_loop = loop;
#ifdef BITDIGGER_WITH_AUDIO
        if (m_device) m_device->setLoop(loop);
#endif
    }
    /// The frame being heard, in frames of the decoded audio.
    std::uint64_t frame(unsigned sampleRate) const {
#ifdef BITDIGGER_WITH_AUDIO
        if (!m_sink || m_frames == 0) return 0;
        const double seconds = static_cast<double>(m_sink->processedUSecs()) / 1e6;
        auto f = m_startFrame + static_cast<std::uint64_t>(seconds * sampleRate);
        return m_loop ? f % m_frames : std::min(f, m_frames - 1);
#else
        (void)sampleRate;
        return 0;
#endif
    }

private:
    QObject* m_owner;
    double m_ratio = 1.0;
    std::uint64_t m_frames = 0;
    std::uint64_t m_startFrame = 0;
    bool m_loop = false;
#ifdef BITDIGGER_WITH_AUDIO
    QAudioSink* m_sink = nullptr;
    PcmDevice* m_device = nullptr;
#endif
};

// ---- panel ---------------------------------------------------------------------------------------------

VoicePanel::VoicePanel(QWidget* parent) : QWidget(parent), m_player(std::make_unique<AudioPlayer>(this)) {
    m_scope = new QComboBox(this);
    m_scope->setObjectName("scope");
    m_scope->addItems({tr("Selection"), tr("Whole data"), tr("From the cursor to the end")});
    m_scope->setToolTip(tr("What to play. A column block selection plays those bits of every row, one after the other "
                           "(for example one timeslot of every E1 / T1 frame)."));
    m_encoding = new QComboBox(this);
    m_encoding->setObjectName("encoding");
    m_encoding->addItems({tr("Signed PCM"), tr("Unsigned PCM"), tr("A-law (G.711)"), tr("µ-law (G.711)")});
    m_bits = new ExprSpinBox(this);
    m_bits->setObjectName("bits");
    m_bits->setRange(1, 32);
    m_bits->setSuffix(tr(" bits"));
    m_slot = new ExprSpinBox(this);
    m_slot->setObjectName("slot");
    m_slot->setRange(0, 64);
    m_slot->setSpecialValueText(tr("same as sample"));
    m_slot->setSuffix(tr(" bits"));
    m_slot->setToolTip(tr("Bits each sample takes in the data, when it is wider than the sample (for example 12-bit "
                          "samples in 16-bit words). The sample is the first bits of the slot; the rest is skipped."));
    m_channels = new ExprSpinBox(this);
    m_channels->setObjectName("channels");
    m_channels->setRange(1, 8);
    m_channels->setToolTip(tr("Interleaved channels: one sample of each channel in turn"));
    m_rate = new QComboBox(this);
    m_rate->setObjectName("rate");
    m_rate->setEditable(true);
    for (int r : {8000, 11025, 16000, 22050, 24000, 32000, 44100, 48000, 96000}) m_rate->addItem(QString::number(r));
    m_rate->setValidator(new QIntValidator(1, 384000, m_rate));
    m_rate->setToolTip(tr("Samples per second (per channel), in Hz"));
    m_order = new QComboBox(this);
    m_order->setObjectName("order");
    m_order->addItems({tr("Big endian"), tr("Little endian")});
    m_order->setToolTip(tr("Byte order of 16-, 24- and 32-bit samples"));
    m_reverse = new QCheckBox(tr("Sample bits LSB first"), this);
    m_reverse->setObjectName("reverse");
    m_reverse->setToolTip(tr("Each sample's bits arrive least significant bit first"));

    m_play = new QToolButton(this);
    m_play->setObjectName("play");
    m_play->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_play->setText(tr("▶ Play"));
    m_stop = new QToolButton(this);
    m_stop->setText(tr("■ Stop"));
    m_loop = new QCheckBox(tr("Loop"), this);
    m_follow = new QCheckBox(tr("Follow in view"), this);
    m_follow->setToolTip(tr("Show the bits being played in the data view"));
    m_follow->setChecked(true);
    m_save = new QPushButton(tr("Save WAV..."), this);
    m_save->setToolTip(tr("Save the decoded audio as a 16-bit WAV file"));
    m_volume = new QSlider(Qt::Horizontal, this);
    m_volume->setRange(0, 100);
    m_volume->setValue(80);
    m_volume->setMaximumWidth(110);
    m_volume->setToolTip(tr("Volume"));
    m_seek = new QSlider(Qt::Horizontal, this);
    m_seek->setObjectName("seek");
    m_time = new QLabel(QStringLiteral("0:00.0 / 0:00.0"), this);
    m_info = new QLabel(this);
    m_info->setWordWrap(true);
    m_wave = new WaveformView(this);
    m_timer = new QTimer(this);
    m_timer->setInterval(40);

    auto* form = new QGridLayout;
    form->addWidget(new QLabel(tr("Play:")), 0, 0);
    form->addWidget(m_scope, 0, 1);
    form->addWidget(new QLabel(tr("Encoding:")), 0, 2);
    form->addWidget(m_encoding, 0, 3);
    form->addWidget(new QLabel(tr("Sample:")), 1, 0);
    form->addWidget(m_bits, 1, 1);
    form->addWidget(new QLabel(tr("Slot:")), 1, 2);
    form->addWidget(m_slot, 1, 3);
    form->addWidget(new QLabel(tr("Rate (Hz):")), 2, 0);
    form->addWidget(m_rate, 2, 1);
    form->addWidget(new QLabel(tr("Channels:")), 2, 2);
    form->addWidget(m_channels, 2, 3);
    form->addWidget(new QLabel(tr("Byte order:")), 3, 0);
    form->addWidget(m_order, 3, 1);
    form->addWidget(m_reverse, 3, 2, 1, 2);
    form->setColumnStretch(1, 1);
    form->setColumnStretch(3, 1);
    auto* transport = new QHBoxLayout;
    transport->addWidget(m_play);
    transport->addWidget(m_stop);
    transport->addWidget(m_seek, 1);
    transport->addWidget(m_time);
    auto* options = new QHBoxLayout;
    options->addWidget(new QLabel(tr("Volume:")));
    options->addWidget(m_volume);
    options->addWidget(m_loop);
    options->addWidget(m_follow);
    options->addStretch(1);
    options->addWidget(m_save);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addLayout(transport);
    layout->addWidget(m_wave, 1);
    layout->addLayout(options);
    layout->addWidget(m_info);

    loadSettings();
    connect(m_encoding, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i >= 2) m_bits->setValue(8); // A-law / µ-law
        updateControls();
    });
    connect(m_bits, &QSpinBox::valueChanged, this, &VoicePanel::updateControls);
    connect(m_play, &QToolButton::clicked, this, [this] { playing() ? pause() : play(); });
    connect(m_stop, &QToolButton::clicked, this, &VoicePanel::stop);
    connect(m_loop, &QCheckBox::toggled, this, [this](bool on) { m_player->setLoop(on); });
    connect(m_volume, &QSlider::valueChanged, this, [this](int v) { m_player->setVolume(v / 100.0); });
    connect(m_save, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getSaveFileName(this, tr("Save WAV"), QStringLiteral("audio.wav"), tr("WAV files (*.wav)"));
        if (!path.isEmpty()) saveWav(path);
    });
    connect(m_timer, &QTimer::timeout, this, &VoicePanel::updatePosition);
    connect(m_seek, &QSlider::sliderPressed, this, [this] { m_seeking = true; });
    connect(m_seek, &QSlider::sliderReleased, this, [this] {
        m_seeking = false;
        seek(static_cast<std::uint64_t>(m_seek->value()) * std::max<std::uint64_t>(1, m_audio.frames() / 100000 + 1));
    });
    m_wave->onSeek = [this](std::uint64_t frame) { seek(frame); };
    // Changed settings: decode again at the next Play.
    for (QComboBox* c : {m_scope, m_encoding, m_order}) {
        connect(c, &QComboBox::currentIndexChanged, this, [this] { stop(); m_audio = {}; m_wave->setAudio(m_audio); saveSettings(); });
    }
    connect(m_rate, &QComboBox::currentTextChanged, this, [this] { stop(); m_audio = {}; m_wave->setAudio(m_audio); saveSettings(); });
    for (QSpinBox* s : {m_bits, m_slot, m_channels}) {
        connect(s, &QSpinBox::valueChanged, this, [this] { stop(); m_audio = {}; m_wave->setAudio(m_audio); saveSettings(); });
    }
    connect(m_reverse, &QCheckBox::toggled, this, [this] { stop(); m_audio = {}; m_wave->setAudio(m_audio); saveSettings(); });
    updateControls();
    if (!AudioPlayer::available()) {
#ifdef BITDIGGER_WITH_AUDIO
        m_info->setText(tr("No audio output device was found: Play is not available, but Save WAV works."));
#else
        m_info->setText(tr("This build has no audio output (built without Qt Multimedia): Save WAV works."));
#endif
    }
}

VoicePanel::~VoicePanel() = default;

AudioFormat VoicePanel::format() const {
    AudioFormat f;
    f.encoding = static_cast<AudioEncoding>(m_encoding->currentIndex());
    f.bitsPerSample = static_cast<unsigned>(m_bits->value());
    f.slotBits = static_cast<unsigned>(m_slot->value());
    f.channels = static_cast<unsigned>(m_channels->value());
    f.sampleRate = m_rate->currentText().toUInt();
    f.littleEndian = m_order->currentIndex() == 1;
    f.reverseBits = m_reverse->isChecked();
    return f;
}

void VoicePanel::setFormat(const AudioFormat& f) {
    m_encoding->setCurrentIndex(static_cast<int>(f.encoding));
    m_bits->setValue(static_cast<int>(f.bitsPerSample));
    m_slot->setValue(static_cast<int>(f.slotBits));
    m_channels->setValue(static_cast<int>(f.channels));
    m_rate->setCurrentText(QString::number(f.sampleRate));
    m_order->setCurrentIndex(f.littleEndian ? 1 : 0);
    m_reverse->setChecked(f.reverseBits);
}

VoicePanel::Scope VoicePanel::scope() const { return static_cast<Scope>(m_scope->currentIndex()); }
void VoicePanel::setScope(Scope s) { m_scope->setCurrentIndex(static_cast<int>(s)); }

bool VoicePanel::hasAudioOutput() const { return AudioPlayer::available(); }

void VoicePanel::updateControls() {
    const bool g711 = m_encoding->currentIndex() >= 2;
    m_bits->setEnabled(!g711);
    const int bits = m_bits->value();
    m_order->setEnabled(bits > 8 && bits % 8 == 0);
    m_play->setEnabled(AudioPlayer::available());
    m_play->setText(playing() ? tr("❚❚ Pause") : tr("▶ Play"));
    m_stop->setEnabled(m_player->active());
}

bool VoicePanel::decode() {
    const AudioFormat f = format();
    if (const std::string why = f.check(); !why.empty()) {
        m_info->setText(QString::fromStdString(why));
        return false;
    }
    std::shared_ptr<const BitSource> source;
    std::vector<DiffRun> ranges;
    if (!m_provider || !m_provider(scope(), source, ranges) || !source || ranges.empty()) {
        m_info->setText(tr("No data to play"));
        return false;
    }
    m_audio = decodeAudio(*source, ranges, f, kMaxSamples / f.channels);
    m_ranges = std::move(ranges);
    m_decodedFormat = f;
    m_wave->setAudio(m_audio);
    m_seek->setRange(0, static_cast<int>(m_audio.frames() / std::max<std::uint64_t>(1, m_audio.frames() / 100000 + 1)));
    m_seek->setValue(0);
    if (m_audio.frames() == 0) {
        m_info->setText(tr("Less than one sample frame (%1 bits) to play").arg(f.frameBits()));
        return false;
    }
    m_info->setText(tr("%L1 samples, %2 at %L3 Hz, %4 channel(s)%5")
                        .arg(m_audio.samples.size())
                        .arg(timeText(m_audio.frames()))
                        .arg(m_audio.sampleRate)
                        .arg(m_audio.channels)
                        .arg(m_audio.truncated ? tr(" — only the first %L1 samples").arg(m_audio.samples.size()) : QString()));
    updatePosition();
    return true;
}

void VoicePanel::play() {
    if (m_player->active() && m_player->paused()) {
        m_player->resume();
        m_timer->start();
        updateControls();
        return;
    }
    if (m_audio.frames() == 0 && !decode()) {
        return;
    }
    const std::uint64_t from = position();
    const QString error = m_player->start(m_audio, from >= m_audio.frames() - 1 ? 0 : from, m_volume->value() / 100.0,
                                          m_loop->isChecked(), [this] {
                                              m_timer->stop();
                                              m_resumeFrame = 0;
                                              updateControls();
                                              updatePosition();
                                              emit playbackAt(false, 0, 0);
                                          });
    if (!error.isEmpty()) {
        m_info->setText(error);
        emit message(error);
        return;
    }
    m_timer->start();
    updateControls();
}

void VoicePanel::pause() {
    if (m_player->active()) {
        m_player->pause();
        m_timer->stop();
        updateControls();
    }
}

void VoicePanel::stop() {
    if (m_player->active()) {
        m_player->stop();
        emit playbackAt(false, 0, 0);
    }
    m_timer->stop();
    m_resumeFrame = 0;
    updateControls();
    updatePosition();
}

bool VoicePanel::playing() const { return m_player->active() && !m_player->paused(); }

std::uint64_t VoicePanel::position() const {
    return m_player->active() ? m_player->frame(m_audio.sampleRate) : m_resumeFrame;
}

void VoicePanel::seek(std::uint64_t frame) {
    if (m_audio.frames() == 0) {
        return;
    }
    frame = std::min(frame, m_audio.frames() - 1);
    const bool wasPlaying = playing();
    m_player->stop();
    m_resumeFrame = frame;
    if (wasPlaying) {
        play();
    } else {
        updateControls();
    }
    updatePosition();
}

BitPos VoicePanel::dataBitOfFrame(std::uint64_t frame) const {
    return streamToDataBit(m_ranges, frame * m_decodedFormat.frameBits());
}

bool VoicePanel::saveWav(const QString& path) {
    if (m_audio.frames() == 0 && !decode()) {
        return false;
    }
    const auto wav = wavFile(m_audio);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
        file.write(reinterpret_cast<const char*>(wav.data()), static_cast<qint64>(wav.size())) != static_cast<qint64>(wav.size())) {
        m_info->setText(tr("Could not write %1: %2").arg(path, file.errorString()));
        return false;
    }
    emit message(tr("Saved %1 (%2)").arg(path, timeText(m_audio.frames())));
    return true;
}

QString VoicePanel::timeText(std::uint64_t frame) const {
    const double s = m_audio.sampleRate ? static_cast<double>(frame) / m_audio.sampleRate : 0.0;
    const int minutes = static_cast<int>(s) / 60;
    return QStringLiteral("%1:%2").arg(minutes).arg(s - minutes * 60.0, 4, 'f', 1, QLatin1Char('0'));
}

void VoicePanel::updatePosition() {
    const std::uint64_t frame = position();
    m_wave->setPosition(frame);
    if (!m_seeking) {
        const QSignalBlocker block(m_seek);
        m_seek->setValue(static_cast<int>(frame / std::max<std::uint64_t>(1, m_audio.frames() / 100000 + 1)));
    }
    m_time->setText(tr("%1 / %2").arg(timeText(frame), timeText(m_audio.frames())));
    if (m_player->active() && m_follow->isChecked()) {
        emit playbackAt(true, dataBitOfFrame(frame), m_decodedFormat.frameBits());
    }
    if (!m_player->active()) {
        updateControls();
    }
}

void VoicePanel::saveSettings() const {
    QSettings s;
    s.setValue("voice/scope", m_scope->currentIndex());
    s.setValue("voice/encoding", m_encoding->currentIndex());
    s.setValue("voice/bits", m_bits->value());
    s.setValue("voice/slot", m_slot->value());
    s.setValue("voice/channels", m_channels->value());
    s.setValue("voice/rate", m_rate->currentText());
    s.setValue("voice/littleEndian", m_order->currentIndex() == 1);
    s.setValue("voice/reverse", m_reverse->isChecked());
}

void VoicePanel::loadSettings() {
    QSettings s;
    m_scope->setCurrentIndex(s.value("voice/scope", 0).toInt());
    m_encoding->setCurrentIndex(s.value("voice/encoding", 2).toInt()); // A-law
    m_bits->setValue(s.value("voice/bits", 8).toInt());
    m_slot->setValue(s.value("voice/slot", 0).toInt());
    m_channels->setValue(s.value("voice/channels", 1).toInt());
    m_rate->setCurrentText(s.value("voice/rate", "8000").toString());
    m_order->setCurrentIndex(s.value("voice/littleEndian", false).toBool() ? 1 : 0);
    m_reverse->setChecked(s.value("voice/reverse", false).toBool());
}

} // namespace bd
