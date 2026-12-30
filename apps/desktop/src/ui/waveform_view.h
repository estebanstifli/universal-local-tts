// The sound of a recording, drawn: its wave, and over it a box around the part that is kept,
// whose edges the person drags to leave out the noise or the silence at the ends.
#pragma once

#include <QString>
#include <QWidget>

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "../recordings.h"

namespace utts::reader {

class WaveformView : public QWidget {
    Q_OBJECT

public:
    explicit WaveformView(QWidget * parent = nullptr);

    // What is written in it while there is no sound to draw.
    void setPlaceholder(const QString & text);
    // How short and how long the part that is kept may be, in seconds.
    void setLimits(double shortest, double longest);

    // Shows a recording with a part of it chosen, which is brought within the limits.
    void setClip(Clip clip, ClipRange selection);
    // Nothing to show: no recording, and none being made.
    void clear();
    const Clip & clip() const { return clip_; }
    ClipRange selection() const { return selection_; }
    void setSelection(ClipRange selection);

    // While a recording is being made there are no samples to draw yet, only how loud the
    // microphone hears: a line of `seconds`, filled from the left as the levels come.
    void startLive(double seconds);
    void addLevel(double at_seconds, float level);
    bool live() const { return live_; }
    int levelCount() const { return static_cast<int>(levels_.size()); }

    // Where the sound that is being listened to is, in seconds from the start of the recording;
    // negative when nothing plays.
    void setPlayhead(double seconds);
    double playhead() const { return playhead_; }

    // Where a sample is drawn, and which sample is drawn at a place: across the widget.
    int xOf(size_t sample) const;
    size_t sampleAt(int x) const;

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void selectionChanged();

protected:
    void paintEvent(QPaintEvent * event) override;
    void resizeEvent(QResizeEvent * event) override;
    void mousePressEvent(QMouseEvent * event) override;
    void mouseMoveEvent(QMouseEvent * event) override;
    void mouseReleaseEvent(QMouseEvent * event) override;
    void keyPressEvent(QKeyEvent * event) override;
    void focusInEvent(QFocusEvent * event) override;
    void focusOutEvent(QFocusEvent * event) override;

private:
    enum class Drag { None, Begin, End, Move, New };
    QRect plot() const;
    Drag partAt(int x) const;
    size_t shortest() const;
    size_t longest() const;
    // The part from a place that stays to one that gives way to the limits, which is after
    // the first or before it.
    ClipRange between(size_t fixed, size_t moving, bool after) const;
    void choose(ClipRange selection);
    void measure();

    Clip clip_;
    ClipRange selection_;
    double shortest_seconds_ = 0.0;
    double longest_seconds_ = 0.0;
    QString placeholder_;

    // The lowest and the highest sample drawn in each column, and the loudest of them all.
    std::vector<std::pair<std::int16_t, std::int16_t>> columns_;
    int peak_ = 0;

    bool live_ = false;
    double live_seconds_ = 0.0;
    std::vector<std::pair<double, float>> levels_;

    double playhead_ = -1.0;

    Drag drag_ = Drag::None;
    int pressed_x_ = 0;
    size_t anchor_ = 0;        // New: the sample where the button went down
    std::ptrdiff_t grip_ = 0;       // Move: from the start of the part to where it was taken
};

}  // namespace utts::reader
