// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Audio.h"

#include <QWidget>

#include <functional>
#include <memory>

class QCheckBox;
class QComboBox;
class QLabel;
class QSlider;
class QSpinBox;
class QToolButton;
class QPushButton;
class QTimer;

namespace bd {

class AudioPlayer;
class WaveformView;

/// Voice Player: decodes the selection (or the whole data, or from the cursor) as audio samples — linear PCM of
/// any width, A-law or µ-law — and plays it, shows the waveform and saves it as a WAV file.
class VoicePanel : public QWidget {
    Q_OBJECT
public:
    enum class Scope { Selection, Whole, FromCursor };
    /// Gives the data and the bit ranges to play for a scope.
    using RangeProvider = std::function<bool(Scope scope, std::shared_ptr<const BitSource>& source, std::vector<DiffRun>& ranges)>;

    explicit VoicePanel(QWidget* parent = nullptr);
    ~VoicePanel() override;

    void setRangeProvider(RangeProvider provider) { m_provider = std::move(provider); }

    AudioFormat format() const;
    void setFormat(const AudioFormat& format);
    Scope scope() const;
    void setScope(Scope scope);

    /// Decodes the audio with the current settings (play does this first). False with a message on failure.
    bool decode();
    const AudioData& audio() const { return m_audio; }
    bool hasAudioOutput() const;

    void play();
    void pause();
    void stop();
    bool playing() const;
    /// Moves the playback position (in frames).
    void seek(std::uint64_t frame);
    std::uint64_t position() const;
    /// Writes the decoded audio as a WAV file.
    bool saveWav(const QString& path);

    /// The data bit of a frame (for showing the playback position).
    BitPos dataBitOfFrame(std::uint64_t frame) const;

signals:
    /// While playing, with "Follow in view": the data bit being played (or no position: `playing` false).
    void playbackAt(bool playing, bd::BitPos bit, std::uint64_t bits);
    void message(const QString& text);

private:
    void updateControls();
    void updatePosition();
    void saveSettings() const;
    void loadSettings();
    QString timeText(std::uint64_t frame) const;

    RangeProvider m_provider;
    QComboBox* m_scope;
    QComboBox* m_encoding;
    QSpinBox* m_bits;
    QSpinBox* m_slot;
    QSpinBox* m_channels;
    QComboBox* m_rate;
    QComboBox* m_order;
    QCheckBox* m_reverse;
    QToolButton* m_play;
    QToolButton* m_stop;
    QCheckBox* m_loop;
    QCheckBox* m_follow;
    QPushButton* m_save;
    QSlider* m_volume;
    QSlider* m_seek;
    QLabel* m_time;
    QLabel* m_info;
    WaveformView* m_wave;
    QTimer* m_timer;
    std::unique_ptr<AudioPlayer> m_player;

    AudioData m_audio;
    std::vector<DiffRun> m_ranges;
    AudioFormat m_decodedFormat;
    bool m_seeking = false;
    std::uint64_t m_resumeFrame = 0; ///< where Play starts when not playing
};

} // namespace bd
