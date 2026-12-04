#pragma once

#include <QObject>
#include <QString>

class QTextToSpeech;

// Reads Workshop's replies aloud, for kids who are still learning to read.
// Uses an offline engine on this computer (Flite, or speech-dispatcher), so
// nothing leaves the laptop. Without one, `available` is false and the app
// shows no read-aloud buttons.
class ReadAloud : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool speaking READ speaking NOTIFY changed)
    Q_PROPERTY(bool autoRead READ autoRead WRITE setAutoRead NOTIFY changed)

public:
    // `engines`: the engines to try, in order of preference.
    explicit ReadAloud(const QStringList &engines = {"flite", "speechd"}, QObject *parent = nullptr);

    bool available() const { return m_tts != nullptr; }
    bool speaking() const;
    bool autoRead() const { return m_autoRead; }
    void setAutoRead(bool on);
    QString engine() const { return m_engine; }

    Q_INVOKABLE void say(const QString &text);
    Q_INVOKABLE void stop();
    // A new reply from Workshop: read it if auto-read is on.
    void replied(const QString &text);

    // The words to speak: no emoji or symbols, which engines read out by name.
    static QString speakable(const QString &text);

signals:
    void changed();

private:
    QTextToSpeech *m_tts = nullptr;
    QString m_engine;
    bool m_autoRead = false;
};
