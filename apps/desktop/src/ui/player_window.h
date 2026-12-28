// The small window that floats over other applications while a text is read. It never takes the
// keyboard focus: the application the user is reading in stays the active one, and the same
// controls are in the notification area menu and behind keyboard shortcuts.
#pragma once

#include <QPoint>
#include <QTimer>
#include <QWidget>

#include "../reader.h"

class QLabel;
class QProgressBar;
class QToolButton;

namespace utts::reader {

class PlayerWindow : public QWidget {
    Q_OBJECT

public:
    explicit PlayerWindow(QWidget * parent = nullptr);

    void setState(Reader::State state);
    void setSentence(const QString & sentence);
    void setProgress(double fraction);
    void setSpeed(double speed);
    void setVoiceName(const QString & name);

    // Shows the window without activating it, where the user left it (a null point: the corner
    // of the screen next to the notification area).
    void present(const QPoint & position);
    // A short message when there is nothing to read; the window goes away again by itself.
    void showNotice(const QString & text, const QPoint & position, int milliseconds = 2600);
    // Hides the window a moment after the reading ended, unless another one started meanwhile.
    void dismissSoon(int milliseconds = 1500);

signals:
    void pauseToggled();
    void stopRequested();
    void previousRequested();
    void nextRequested();
    void speedStepRequested(int direction);
    void voiceRequested();
    void moved(const QPoint & position);

protected:
    void changeEvent(QEvent * event) override;
    void paintEvent(QPaintEvent * event) override;
    void mousePressEvent(QMouseEvent * event) override;
    void mouseMoveEvent(QMouseEvent * event) override;
    void mouseReleaseEvent(QMouseEvent * event) override;

private:
    QToolButton * button(const QString & name, const QString & tip);
    void place(const QPoint & position);
    void stayInactive();
    void appear();
    void updateIcons();

    QLabel * status_ = nullptr;
    QLabel * sentence_ = nullptr;
    QProgressBar * progress_ = nullptr;
    QToolButton * pause_ = nullptr;
    QToolButton * previous_ = nullptr;
    QToolButton * next_ = nullptr;
    QToolButton * stop_ = nullptr;
    QToolButton * slower_ = nullptr;
    QToolButton * faster_ = nullptr;
    QToolButton * voice_ = nullptr;
    QLabel * speed_ = nullptr;
    QString voice_name_;
    Reader::State state_ = Reader::State::Idle;
    QTimer hide_;
    QPoint drag_offset_;
    bool dragging_ = false;
};

}  // namespace utts::reader
